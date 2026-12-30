#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <string>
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
// The height the Sky Dome's clouds pretend to float at, which with each ring's pretend distance sets its elevation
constexpr float kCloudRingHeight = 675.0f;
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

float CloudWindSpeed(const PostFxFrame& frame) {
    const PostFxSky& sky = frame.params->sky;
    return std::hypot(sky.cloudWind[0], sky.cloudWind[1]);
}

// Turns a ring's shapes, and its billows a little faster
void TurnClouds(float turn, float turned[2]) {
    turned[0] = std::fmod(turned[0] - turn, 2.0f * kPi);
    turned[1] = std::fmod(turned[1] - turn * kBillowDrift, 2.0f * kPi);
}

// From 0 for a cloud sea's farthest bank to 1 for its nearest
float BankNearness(int bank, int banks) {
    return (float)bank / (banks - 1);
}

float BankRadius(const PostFxCloudSea& sea, float nearness) {
    return std::max(sea.farRadius + (sea.nearRadius - sea.farRadius) * nearness, 1.0f);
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

// The sky shader's arrays of the dome's rings are sized to the renderer's
const char* PostFxOGL::SkyShaderDefines() {
    static const std::string defines = "#define DOME_RINGS " + std::to_string(kCloudRings) + "\n";
    return defines.c_str();
}

const char* PostFxOGL::CloudSeaShaderDefines() {
    static const std::string defines = "#define SEA_BANKS " + std::to_string(kCloudSeaBanks) + "\n";
    return defines.c_str();
}

// The clouds drift on the renderer's clock, so they move smoothly between game ticks
void PostFxOGL::AdvanceClouds(const PostFxFrame& frame) {
    float step = mCloudMovedAt < 0.0f ? 0.0f : std::clamp(mTime - mCloudMovedAt, 0.0f, kMaxCloudStep);
    mCloudMovedAt = mTime;
    AdvanceCloudLayer(frame, step);
    AdvanceCloudRings(frame, step);
    AdvanceCloudSea(frame, step);
}

void PostFxOGL::AdvanceCloudLayer(const PostFxFrame& frame, float step) {
    const PostFxSky& sky = frame.params->sky;
    float tile = CloudTileSize(frame.params->settings);
    for (int i = 0; i < 2; i++) {
        // Kept within a few repeats, where floats stay precise
        mCloudOffset[i] = std::fmod(mCloudOffset[i] - sky.cloudWind[i] * step, tile * 4.0f);
        mCloudDetailOffset[i] = std::fmod(mCloudDetailOffset[i] - sky.cloudWind[i] * step * kBillowDrift, tile * 4.0f);
    }
}

// A ring turns as fast as wind this strong would carry clouds that far off across the sky
void PostFxOGL::AdvanceCloudRings(const PostFxFrame& frame, float step) {
    float moved = CloudWindSpeed(frame) * step;
    for (int i = 0; i < kCloudRings; i++) {
        TurnClouds(moved / kCloudRingDistance[i], mCloudRingTurn[i]);
    }
}

void PostFxOGL::AdvanceCloudSea(const PostFxFrame& frame, float step) {
    if (!PostFxWantsCloudSea(*frame.params)) {
        return;
    }
    float moved = CloudWindSpeed(frame) * step;
    for (int i = 0; i < kCloudSeaBanks; i++) {
        TurnClouds(moved / BankRadius(frame.params->sky.cloudSea, BankNearness(i, kCloudSeaBanks)), mCloudSeaTurn[i]);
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
    BindTexture(kUnitCloud, mCloudTex.id);
}

void PostFxOGL::SetCloudLightUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    glUniform3fv(p.Loc("uCloudLitColor"), 1, params.sky.cloudLitColor);
    glUniform3fv(p.Loc("uCloudShadeColor"), 1, params.sky.cloudShadeColor);
    float flash =
        params.settings.lightning ? params.lightningFlash * params.settings.lightningStrength * kCloudFlash : 0.0f;
    glUniform3f(p.Loc("uCloudFlash"), kLightningCloudColor[0] * flash, kLightningCloudColor[1] * flash,
                kLightningCloudColor[2] * flash);
}

// Only the sky pass sees the clouds themselves; everything else sees the shade of the layer
void PostFxOGL::SetCloudDomeUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    glUniform1i(p.Loc("uCloudDome"), s.cloudStyle == POSTFX_CLOUDS_DOME);
    glUniform1f(p.Loc("uCloudTallness"), std::max(s.cloudTallness, 0.1f));
    float elevations[kCloudRings];
    for (int i = 0; i < kCloudRings; i++) {
        elevations[i] = std::atan(kCloudRingHeight / kCloudRingDistance[i]);
    }
    glUniform1fv(p.Loc("uCloudRingElevation"), kCloudRings, elevations);
    glUniform2fv(p.Loc("uCloudRingTurn"), kCloudRings, &mCloudRingTurn[0][0]);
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
    Program& p = mSkyProgram;
    BindTexture(kUnitDepth, mOpaqueScene.depth.id);
    SetViewUniforms(p, frame);
    SetCloudUniforms(p, frame);
    SetCloudDomeUniforms(p, frame);
    SetStarUniforms(p, frame);
    SetCloudLightUniforms(p, frame);
    BlendFullscreen(target.fbo, (int)target.width, (int)target.height, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

void PostFxOGL::SetCloudSeaUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxCloudSea& sea = frame.params->sky.cloudSea;
    const PostFxSettings& s = frame.params->settings;
    float radii[kCloudSeaBanks], crests[kCloudSeaBanks];
    for (int i = 0; i < kCloudSeaBanks; i++) {
        float nearness = BankNearness(i, kCloudSeaBanks);
        radii[i] = BankRadius(sea, nearness);
        crests[i] = sea.farY + (sea.nearY - sea.farY) * nearness;
    }
    glUniform2fv(p.Loc("uSeaCenter"), 1, sea.center);
    glUniform1f(p.Loc("uSeaFloorY"), sea.floorY);
    glUniform1f(p.Loc("uSeaTallness"), std::max(s.cloudTallness, 0.1f));
    glUniform1fv(p.Loc("uSeaRadius"), kCloudSeaBanks, radii);
    glUniform1fv(p.Loc("uSeaCrestY"), kCloudSeaBanks, crests);
    glUniform2fv(p.Loc("uSeaTurn"), kCloudSeaBanks, &mCloudSeaTurn[0][0]);
    // The floor drifts as the cloud layer does, at the layer's own scale so that its drift wraps unseen
    glUniform1f(p.Loc("uSeaTileSize"), CloudTileSize(s));
    glUniform2fv(p.Loc("uCloudOffset"), 1, mCloudOffset);
    glUniform2fv(p.Loc("uCloudDetailOffset"), 1, mCloudDetailOffset);
    BindTexture(kUnitCloud, mCloudTex.id);
}

// The clouds below a scene that stands above them, over the sky and whatever the game drew beyond them
void PostFxOGL::RunCloudSeaPass(const FramebufferOGL& target, const PostFxFrame& frame) {
    if (!Ready(mCloudSeaProgram)) {
        return;
    }
    Program& p = mCloudSeaProgram;
    BindTexture(kUnitDepth, mOpaqueScene.depth.id);
    SetViewUniforms(p, frame);
    SetCloudLightUniforms(p, frame);
    SetCloudSeaUniforms(p, frame);
    BlendFullscreen(target.fbo, (int)target.width, (int)target.height, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

} // namespace Fast
#endif
