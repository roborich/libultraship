#pragma once

#include "fast/postfx_frame.h"

#include <cmath>
#include <string>

namespace Fast {

// Helpers the GL post-fx sources share

struct Vec3 {
    float x, y, z;
};

inline Vec3 ToVec3(const float v[3]) {
    return { v[0], v[1], v[2] };
}

inline Vec3 Add(Vec3 a, Vec3 b) {
    return { a.x + b.x, a.y + b.y, a.z + b.z };
}

inline Vec3 Sub(Vec3 a, Vec3 b) {
    return { a.x - b.x, a.y - b.y, a.z - b.z };
}

inline Vec3 Scale(Vec3 v, float s) {
    return { v.x * s, v.y * s, v.z * s };
}

inline float Dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 Cross(Vec3 a, Vec3 b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

// Falls back to straight up for vectors with no direction, including ones that aren't finite
inline Vec3 Normalize(Vec3 v) {
    float len = std::sqrt(Dot(v, v));
    return std::isfinite(len) && len > 1e-6f ? Vec3{ v.x / len, v.y / len, v.z / len } : Vec3{ 0.0f, 1.0f, 0.0f };
}

// A GLSL vector of the values
template <size_t N> std::string GlslVec(const float (&values)[N]) {
    std::string out = "vec" + std::to_string(N) + "(";
    for (size_t i = 0; i < N; i++) {
        out += (i > 0 ? ", " : "") + std::to_string(values[i]);
    }
    return out + ")";
}

// Texture units, each read under one sampler name
enum PostFxTextureUnit {
    kUnitScene,
    kUnitDepth,
    kUnitShadowMap,
    kUnitOpaqueDepth,
    kUnitLight,
    kUnitBounce,
    kUnitPointShadow,
    kUnitPointShadowMap,
    kUnitFog,
    kUnitSkyMap,
    kUnitGBufferNormal,
    kUnitGBufferMaterial,
    kUnitGBufferSurfaceNormal,
    kUnitGBufferRelief,
    kUnitGBufferMotion,
    kUnitBloom,
    kUnitShadowRaw,
    kUnitKept,
    kUnitNoise,
    kUnitFloors,
    kUnitCloud,
    kUnitWindowLight,
    kUnitWindowMap,
    kUnitTerrain,
    kUnitTerrainLayers,
    kUnitTerrainEdges,
    kUnitFrontDepth,
    kUnitCount,
    // The grass passes' own textures, on units their programs read nothing else from
    kUnitGroundTex0 = kUnitScene,
    kUnitGroundTex1 = kUnitDepth,
    kUnitGrowth0 = kUnitLight,
    kUnitHeights0 = kUnitGroundTex0, // Ice crystals read no surface colors
    kUnitHeights1 = kUnitGroundTex1,
    kUnitGrowth1 = kUnitBounce,
    kUnitGroundColor = kUnitShadowMap,
    kUnitGroundData = kUnitOpaqueDepth,
    kUnitGroundKinds = kUnitPointShadowMap,
    kUnitCorners = kUnitBloom,
    kUnitPlantTris = kUnitPointShadow,
    kUnitLeafClaims = kUnitCloud,
    kUnitLeafKeep = kUnitWindowMap,
    kUnitFlowers = kUnitCloud,
    kUnitMossClumps = kUnitFog,
    // The fog pass's own
    kUnitMistMap = kUnitBloom,
    // The air map, read by the plants and the fog, neither of which reads actors' motion
    kUnitAirMap = kUnitGBufferMotion,
    // ...and the stir map with it, on units neither reads anything else from
    kUnitStirMap = kUnitShadowRaw,
    kUnitStirChurn = kUnitKept,
    // The stir map's steps' own
    kUnitStirIn = kUnitScene,
    kUnitStirInChurn = kUnitDepth,
    kUnitStirPressure = kUnitLight,
    // The temporal passes' own textures, on units their programs read nothing else from
    kUnitTerm0 = kUnitLight,
    kUnitTerm1 = kUnitBounce,
    kUnitTerm2 = kUnitPointShadow,
    kUnitTerm3 = kUnitWindowLight,
    kUnitHistory0 = kUnitGBufferNormal,
    kUnitHistory1 = kUnitGBufferMaterial,
    kUnitHistory2 = kUnitGBufferSurfaceNormal,
    kUnitHistory3 = kUnitGBufferRelief,
    kUnitHistoryDepth = kUnitKept,
    kUnitHistorySurface = kUnitKept,
    kUnitOpaqueImage = kUnitGBufferMaterial,
    kUnitWorldImage = kUnitGBufferSurfaceNormal,
    // The water surface's own textures: the game's water textures, on units its program reads nothing else from
    kUnitWaterTex0 = kUnitBloom,
    kUnitWaterTex1 = kUnitPointShadow,
    // What running water carries, read by the water's surface and the falls
    kUnitRunningWater = kUnitWindowMap,
    // The mist where waterfalls land, read by the world pass
    kUnitFallMist = kUnitWindowMap,
    // How wet surfaces are, likewise
    kUnitWet = kUnitBounce,
    // Falling snow, which no lights or windows reach
    kUnitSnowWays = kUnitWindowMap,
    // Footprints, read by the opaque composite
    kUnitFootprints = kUnitBloom,
    kUnitFootprintShade = kUnitFog,
    // The lava's light, a 3D texture, and where it lies. The fog reads the light too.
    kUnitLavaLight = kUnitPointShadow,
    kUnitLavaShore = kUnitKept,
    kUnitLavaCells = kUnitBloom,
    kUnitLavaChips = kUnitFog,
    // A large explosion's fire, drawn at half resolution, and its depth
    kUnitBlastHalf = kUnitFog,
    kUnitBlastHalfDepth = kUnitBloom,
};

// The draw buffer, and fragment output, the game shader writes the translucent world's view depth to
// (gfx_opengl_postfx_front_depth.cpp)
constexpr int kTranslucentDepthBuffer = 6;

// A water box's waves: how high they stand, in world units, and the longest one's wavenumber, radians per world unit
struct PostFxWaves {
    float amp;
    float k;
};
PostFxWaves PostFxWavesFor(float waveHeight, float waveScale);
// How many waves the water's surface sums, from the longest down (WAVE_OCTAVES in kWaterFs)
constexpr int kPostFxWaveOctaves = 28;
// Cells along each side of the grid of specks around the eye under water (kSpecksVs)
constexpr int kSpeckGrid = 20;
// Puffs of mist in the air at once where a waterfall lands (kFallMistVs)
constexpr int kFallPuffs = 44;
// ...and down its length
constexpr int kFallSidePuffs = 56;
// ...and where it lands
constexpr int kFallLandingPuffs = 48;
constexpr int kFallAllPuffs = kFallPuffs + kFallSidePuffs + kFallLandingPuffs;
// Each of the game's triangles in a fall is split into this many squared
constexpr int kFallMeshSplit = 14;
constexpr int kFountainMeshSplit = 1; // ...but not those of a fountain, which come round already

// Whether a run of triangles, whose corners lie stride floats apart, lies wholly out of view
bool PostFxOutOfView(const PostFxFrame& frame, const float* firstWorld, size_t stride, size_t vertCount);

// Sets how far the bound texture's filtering stretches along a squeezed axis, up to what the driver supports
void PostFxSetAnisotropy(float wanted);

// The clump layout and constants the plants' shaders are compiled with, from the backend's
const char* GrassShaderDefines();
// ...and the vines' layout, for the shaders of plants on walls
const char* WallShaderDefines();
// ...and the flowers', placed as plants on walls are
const char* FlowerShaderDefines();
// ...and the ice crystals', likewise
const char* IceShaderDefines();
// The layout and constants the window shaders are compiled with
const char* WindowShaderDefines();
// The wind the air map is drawn from (kPostFxWindDir and the rest)
const char* WindShaderDefines();
// World units from the camera that the air map reaches, and its texels along a side
constexpr float kAirRange = 5000.0f;
constexpr int kAirMapSize = 512;
// A map of size texels a side reaching range from the eye, on whole texels of the world: world x and z of its corner,
// world units a texel, 1 / its size in world units
void MapRectAround(const float eye[3], float range, int size, float rect[4]);
// World units from Link that the stir map reaches, and its texels along a side
constexpr float kStirRange = 400.0f;
constexpr int kStirMapSize = 160;
// Ground under and beside water is wet in any weather
inline bool PostFxWantsShoreWetness(const PostFxParams& params) {
    return params.settings.wetSurfaces && params.numWaterPlanes > 0;
}

// Falling snow (gfx_opengl_postfx_snow.cpp)
const char* SnowVs();
const char* SnowFs();
const char* SnowShaderDefines();
// Dust floating indoors (gfx_opengl_postfx_dust.cpp)
const char* DustVs();
const char* DustFs();
const char* DustShaderDefines();
// Lava, its light in the air, and the hot air and embers over it (gfx_opengl_postfx_lava.cpp)
const char* LavaFs();
const char* ShimmerFinalFs(); // The final pass, seen through the hot air
const char* LavaEmbersVs();
const char* LavaEmbersFs();
const char* LavaShaderDefines();
// Flames, and the hot air over them for the final pass (gfx_opengl_postfx_flames.cpp)
const char* FlameVs();
const char* FlameFs();
const char* FlameShimmer();
const char* FlameShaderDefines();
// Explosions (gfx_opengl_postfx_blasts.cpp)
const char* BlastVs();
const char* BlastFs();
const char* BlastShaderDefines();
const char* BlastHalfShaderDefines();
const char* FogFs();
// How much lights of a room stand out where the scene's own light is dim
float PointGain(const PostFxParams& params);
// The wind, and how far the mist reaches
const char* FogShaderDefines();
// Share of the air's motion the ground cover's banks move with, which carries what Link stirs of it along too
constexpr float kFogShare = 0.5f;
// World units a second the steady wind carries the air the cover drifts in, at Fog Drift 1. The gusts that bend the
// plants carry it back and forth on top of that, this many times as far at Fog Sway 1, so that it shows.
constexpr float kFogSteadyWind = kPostFxWindSpeed * 0.4f;
constexpr float kFogSwayGain = 1.5f;
inline float FogSway(const PostFxSettings& s) {
    return kFogSwayGain * (s.fogSway > 0.0f ? s.fogSway : 0.0f);
}
// World units from the camera that the mist reaches, and its map with it, and the map's texels along a side
constexpr float kMistRange = 5000.0f;
constexpr int kMistMapSize = 512;

// Whether any of a box may show in a view (column-major clip matrix). A depth-clamped view flattens what lies outside
// its depth range onto it instead of dropping it, so only its sides cull.
bool PostFxBoxVisible(const float m[16], const PostFxBounds& b, bool depthClamped);
// The same for any shape with these corners whose sides are flat
bool PostFxCornersVisible(const float m[16], const Vec3 corners[8], bool depthClamped);

} // namespace Fast
