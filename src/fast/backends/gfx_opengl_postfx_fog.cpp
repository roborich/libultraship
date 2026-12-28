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

// What reads the terrain map: the mist and the ground cover lie on it, the haze thins above its floors, ground plants
// grow on any of its floors, shores are damp where it dips under the water, and no snow falls under its floors
bool WantsTerrain(const PostFxParams& params) {
    const PostFxSettings& s = params.settings;
    return s.groundMist || s.groundCover || s.haze || s.snowfall || PostFxWantsPlants(params) ||
           PostFxWantsShoreWetness(params);
}

// Heights relative to baseY, but for the layers past each texel's last floor
std::vector<float> RelativeLayers(const PostFxTerrainMap& map, float baseY) {
    std::vector<float> relative(map.layers);
    for (float& y : relative) {
        y = y == PostFxTerrainMap::kNoLayer ? y : y - baseY;
    }
    return relative;
}

struct TextureFormat {
    GLint internalFormat;
    GLenum format;
    GLenum type;
    GLint filter;
};

// The terrain map's heights are filtered; its layers are read texel by texel
constexpr TextureFormat kTerrainFormat = { GL_RGB16F, GL_RGB, GL_FLOAT, GL_LINEAR };
constexpr TextureFormat kLayersFormat = { GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_NEAREST };
constexpr TextureFormat kEdgesFormat = { GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_NEAREST };

void UploadTexture(GLuint id, const TextureFormat& f, int width, int height, const void* data) {
    glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, f.internalFormat, width, height, 0, f.format, f.type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f.filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f.filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

} // namespace

const char* FogShaderDefines() {
    static const std::string defines = std::string(WindShaderDefines()) + "#define MIST_RANGE " +
                                       std::to_string(kMistRange) + "\n#define FOG_SHARE " + std::to_string(kFogShare) +
                                       "\n#define TERRAIN_STEP " + std::to_string(PostFxTerrainMap::kStep) +
                                       "\n#define EDGE_REACH " + std::to_string(PostFxTerrainMap::kEdgeReach) + "\n";
    return defines.c_str();
}

// Built when the scene's floors change, which is when a scene loads, while any fog setting reads it, so that the fog
// pass starting later in the scene, as the mist rises or the sun comes out, doesn't wait on it
void PostFxOGL::UpdateTerrainMap(const PostFxParams& params) {
    if (!WantsTerrain(params) || (mTerrainBuilt && mTerrainVersion == params.floorsVersion)) {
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
    for (float& y : relative) {
        y -= mTerrainBaseY;
    }
    for (Texture* t : { &mTerrain, &mTerrainLayers, &mTerrainEdges }) {
        if (t->id == 0) {
            glGenTextures(1, &t->id);
        }
    }
    glActiveTexture(GL_TEXTURE0 + kUnitTerrain);
    UploadTexture(mTerrain.id, kTerrainFormat, map.width, map.height, relative.data());
    UploadTexture(mTerrainLayers.id, kLayersFormat, map.width, map.height, RelativeLayers(map, mTerrainBaseY).data());
    UploadTexture(mTerrainEdges.id, kEdgesFormat, map.width * PostFxTerrainMap::kLayers, map.height, map.edges.data());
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

// The terrain map and its layers of floors (kTerrainRead), for the fog and the ground map
void PostFxOGL::SetTerrainUniforms(Program& p) {
    bool on = mTerrain.width > 0;
    BindTexture(kUnitTerrain, on ? mTerrain.id : mNoise.id);
    BindTexture(kUnitTerrainLayers, on ? mTerrainLayers.id : mNoise.id);
    BindTexture(kUnitTerrainEdges, on ? mTerrainEdges.id : mNoise.id);
    glUniform1f(p.Loc("uTerrainOn"), on ? 1.0f : 0.0f);
    glUniform4fv(p.Loc("uTerrainRect"), 1, mTerrainRect);
    glUniform1f(p.Loc("uTerrainBaseY"), mTerrainBaseY);
}

// What the mist lies on (kPreludeFloors), for the mist map and the fog pass
void PostFxOGL::SetFloorUniforms(Program& p, const PostFxFrame& frame) {
    SetTerrainUniforms(p);
    glUniform1f(p.Loc("uMistGroundY"), frame.params->mistGroundY);
    glUniform4fv(p.Loc("uMistMapRect"), 1, mMistMapRect);
    SetWaterUniforms(p, frame);
}

// What the ground cover lies on and how the air moves it (kPreludeCover), for the fog pass
void PostFxOGL::SetCoverUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    SetAirUniforms(p);
    BindTexture(kUnitNoise, mNoise.id);
    glUniform1f(p.Loc("uCoverCanopy"), s.grass ? s.grassHeight * kCoverCanopy : 0.0f);
    glUniform2fv(p.Loc("uFogSteady"), 1, mFogDrifted);
    glUniform1f(p.Loc("uFogSway"), FogSway(s));
    glUniform1f(p.Loc("uFogBoiled"), mFogBoiled);
}

void PostFxOGL::RunMistMap(const PostFxFrame& frame) {
    MapRectAround(frame.eye, kMistRange, kMistMapSize, mMistMapRect);
    Program& p = mMistMapProgram;
    SetViewUniforms(p, frame);
    SetFloorUniforms(p, frame);
    DrawFullscreen(mMistMap.fbo, kMistMapSize, kMistMapSize);
}

} // namespace Fast

#endif
