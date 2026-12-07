#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "fast/postfx_terrain.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <chrono>
#include <string>
#include <utility>
#include <vector>

#include <spdlog/spdlog.h>

// The map of the scene's ground that the fog pass lays its mist on

namespace Fast {

namespace {

// Share of the grass's height that the ground cover lies on top of, so that it covers the bare ground past where the
// grass is drawn as it does the grass
constexpr float kCoverCanopy = 0.8f;

// Lowest and highest of the map's heights. It holds them relative to their middle, so that half floats keep them to
// within a unit or two where they span under 8192 units, and two or four where they span more.
std::pair<float, float> HeightRange(const PostFxTerrainMap& map) {
    float lo = 1e30f, hi = -1e30f;
    for (size_t i = 0; i < map.texels.size(); i += PostFxTerrainMap::kChannels) {
        lo = std::min(lo, map.texels[i + PostFxTerrainMap::kLowest]);
        hi = std::max(hi, map.texels[i + PostFxTerrainMap::kHighest]);
    }
    return { lo, hi };
}

// Fog settings that read the terrain map: the mist and the ground cover lie on it, and god rays thin above its floors
bool WantsTerrain(const PostFxSettings& s) {
    return s.groundMist || s.groundCover || s.godRays;
}

} // namespace

const char* FogShaderDefines() {
    static const std::string defines = std::string(WindShaderDefines()) + "#define MIST_RANGE " +
                                       std::to_string(kMistRange) + "\n#define COVER_SHARE " +
                                       std::to_string(kCoverShare) + "\n";
    return defines.c_str();
}

// Built when the scene's floors change, which is when a scene loads, while any fog setting reads it, so that the fog
// pass starting later in the scene, as the mist rises or the sun comes out, doesn't wait on it
void PostFxOGL::UpdateTerrainMap(const PostFxParams& params) {
    if (!WantsTerrain(params.settings) || (mTerrainBuilt && mTerrainVersion == params.floorsVersion)) {
        return;
    }
    SavedState saved = SaveState();
    BuildTerrainMap(params);
    RestoreState(saved);
}

void PostFxOGL::BuildTerrainMap(const PostFxParams& params) {
    mTerrainBuilt = true;
    mTerrainVersion = params.floorsVersion;
    auto start = std::chrono::steady_clock::now();
    PostFxTerrainMap map = BuildPostFxTerrainMap(params.floorTris, params.numFloorTris);
    if (map.Empty()) {
        mTerrain.width = mTerrain.height = 0;
        return;
    }
    auto [lowY, highY] = HeightRange(map);
    mTerrainBaseY = (lowY + highY) * 0.5f;
    std::vector<float> relative(map.texels);
    for (size_t i = 0; i < relative.size(); i += PostFxTerrainMap::kChannels) {
        for (int c : { PostFxTerrainMap::kHighest, PostFxTerrainMap::kLowest, PostFxTerrainMap::kSmooth }) {
            relative[i + c] -= mTerrainBaseY;
        }
    }
    if (mTerrain.id == 0) {
        glGenTextures(1, &mTerrain.id);
    }
    BindTexture(kUnitTerrain, mTerrain.id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, map.width, map.height, 0, GL_RGBA, GL_FLOAT, relative.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    mTerrain.width = map.width;
    mTerrain.height = map.height;
    mTerrainRect[0] = map.originX;
    mTerrainRect[1] = map.originZ;
    mTerrainRect[2] = 1.0f / (map.width * map.texelSize);
    mTerrainRect[3] = 1.0f / (map.height * map.texelSize);
    float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count();
    SPDLOG_INFO("PostFx: terrain map {}x{} at {:.1f} units a texel, {:.0f} units high, from {} floors in {:.1f} ms",
                map.width, map.height, map.texelSize, highY - lowY, params.numFloorTris, ms);
}

// canopy: how high the grass stands where it grows, which the ground cover lies on
void PostFxOGL::SetTerrainUniforms(Program& p, float canopy) {
    bool on = mTerrain.width > 0;
    BindTexture(kUnitTerrain, on ? mTerrain.id : mNoise.id);
    glUniform1f(p.Loc("uTerrainOn"), on ? 1.0f : 0.0f);
    glUniform4fv(p.Loc("uTerrainRect"), 1, mTerrainRect);
    glUniform1f(p.Loc("uTerrainBaseY"), mTerrainBaseY);
    glUniform1f(p.Loc("uCoverCanopy"), canopy);
}

// What the mist lies on and how the wind moves it, for the mist map and the fog pass
void PostFxOGL::SetMistUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    SetTerrainUniforms(p, s.grass ? s.grassHeight * kCoverCanopy : 0.0f);
    SetAirUniforms(p);
    BindTexture(kUnitNoise, mNoise.id);
    glUniform1f(p.Loc("uMistGroundY"), frame.params->mistGroundY);
    glUniform2fv(p.Loc("uMistSteady"), 1, mMistDrifted);
    glUniform1f(p.Loc("uMistSway"), MistSway(s));
    glUniform1f(p.Loc("uMistBoiled"), mMistBoiled);
    glUniform4fv(p.Loc("uMistMapRect"), 1, mMistMapRect);
    SetWaterUniforms(p, *frame.params);
}

void PostFxOGL::RunMistMap(const PostFxFrame& frame) {
    MapRectAround(frame.eye, kMistRange, kMistMapSize, mMistMapRect);
    Program& p = mMistMapProgram;
    SetViewUniforms(p, frame);
    SetMistUniforms(p, frame);
    DrawFullscreen(mMistMap.fbo, kMistMapSize, kMistMapSize);
}

} // namespace Fast

#endif
