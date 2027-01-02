#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "fast/postfx_terrain.h"
#include "gfx_opengl_postfx_devtools.h"
#include "gfx_opengl_postfx_shaders.h"
#include "gfx_opengl_postfx_grass_shaders.h"
#include "gfx_opengl_postfx_ice_shaders.h"
#include "gfx_opengl_postfx_walls_shaders.h"
#include "gfx_opengl_postfx_flowers_shaders.h"
#include "gfx_opengl_postfx_sky_shaders.h"
#include "gfx_opengl_postfx_snow_shaders.h"
#include "gfx_opengl_postfx_air_shaders.h"
#include "gfx_opengl_postfx_falls_shaders.h"
#include "gfx_opengl_postfx_fog_shaders.h"
#include "gfx_opengl_postfx_footprints_shaders.h"
#include "gfx_opengl_postfx_windows_shaders.h"
#include "gfx_opengl_postfx_aa_shaders.h"
#include "gfx_opengl_postfx_water_shaders.h"
#include "gfx_opengl_postfx_wet_shaders.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include <spdlog/spdlog.h>

namespace Fast {

namespace {

// The ground map's and the plants' shaders, put together from the parts they share
const char* GroundMapFs() {
    static const std::string source =
        std::string(PostFxShaders::kGrowthCodes) + PostFxShaders::kTextureMix + PostFxShaders::kGroundMapFs;
    return source.c_str();
}

const char* FloorFs() {
    return PostFxShaders::kFloorFs;
}

// What every plant's vertex shader starts with: they all bend with the air
std::string PlantVsBase() {
    return std::string(PostFxShaders::kNoise) + PostFxShaders::kAirRead + PostFxShaders::kPlantVsBase;
}

const char* GrassVs() {
    static const std::string source = PlantVsBase() + PostFxShaders::kGrowthCodes + PostFxShaders::kGroundMapRead +
                                      PostFxShaders::kGroundPlantsVs + PostFxShaders::kGrassBladeVs +
                                      PostFxShaders::kWaterBoxes + PostFxShaders::kGrassWater +
                                      PostFxShaders::kGrassVsMain;
    return source.c_str();
}

const char* GroundMossVs() {
    static const std::string source = PlantVsBase() + PostFxShaders::kGrowthCodes + PostFxShaders::kGroundMapRead +
                                      PostFxShaders::kGroundPlantsVs + PostFxShaders::kMossClumpMapRead +
                                      PostFxShaders::kMossVs + PostFxShaders::kGroundMossVsMain;
    return source.c_str();
}

const char* WallMossVs() {
    static const std::string source = PlantVsBase() + PostFxShaders::kGrowthCodes + PostFxShaders::kMossClumpMapRead +
                                      PostFxShaders::kMossVs + PostFxShaders::kPlacedPlantsVs +
                                      PostFxShaders::kTextureMix + PostFxShaders::kWallColorVs +
                                      PostFxShaders::kWallMossVsMain;
    return source.c_str();
}

const char* WallGrassVs() {
    static const std::string source = PlantVsBase() + PostFxShaders::kGrowthCodes + PostFxShaders::kGroundMapRead +
                                      PostFxShaders::kGrassBladeVs + PostFxShaders::kPlacedPlantsVs +
                                      PostFxShaders::kTextureMix + PostFxShaders::kWallColorVs +
                                      PostFxShaders::kWallGrassVsMain;
    return source.c_str();
}

const char* FlowerVs() {
    static const std::string source =
        PlantVsBase() + PostFxShaders::kGrowthCodes + PostFxShaders::kPlacedPlantsVs + PostFxShaders::kFlowerVsMain;
    return source.c_str();
}

const char* IceVs() {
    static const std::string source =
        PlantVsBase() + PostFxShaders::kGrowthCodes + PostFxShaders::kPlacedPlantsVs + PostFxShaders::kIceVsMain;
    return source.c_str();
}

// Vines' shared code, then what a pass does with each plant
std::string WallVinesVsWith(const char* main) {
    return PlantVsBase() + PostFxShaders::kGrowthCodes + PostFxShaders::kPlacedPlantsVs +
           PostFxShaders::kWallVinesVsMain + PostFxShaders::kLeafRoomVs + main;
}

// Where moss's plants lie in their clumps
const char* MossClumpMapFs() {
    static const std::string source =
        std::string(PostFxShaders::kNoise) + PostFxShaders::kMossClumps + PostFxShaders::kMossClumpMapFs;
    return source.c_str();
}

const char* WallVinesVs() {
    static const std::string source = WallVinesVsWith(PostFxShaders::kVineDrawMain);
    return source.c_str();
}

const char* LeafClaimsVs() {
    static const std::string source = WallVinesVsWith(PostFxShaders::kLeafClaimsVsMain);
    return source.c_str();
}

const char* LeafKeepVs() {
    static const std::string source = WallVinesVsWith(PostFxShaders::kLeafKeepVsMain);
    return source.c_str();
}

// DEPTH_SCALE: the game's GLES vertex shader squeezes depth into the front of the range
#ifdef __APPLE__
constexpr const char* kVersionHeader = "#version 410 core\n#define DEPTH_SCALE 1.0\n";
#elif defined(USE_OPENGLES)
constexpr const char* kVersionHeader = "#version 300 es\nprecision highp float;\nprecision highp int;\n"
                                       "precision highp sampler2D;\nprecision highp sampler2DShadow;\n"
                                       "#define DEPTH_SCALE 0.3\n";
#else
constexpr const char* kVersionHeader = "#version 330 core\n#define DEPTH_SCALE 1.0\n";
#endif
// The surface normal alpha grass marks its normals with in the G-buffer (exact in its 2 alpha bits)
constexpr const char* kSharedDefines = "#define GRASS_NORMAL_ALPHA (2.0 / 3.0)\n"
                                       "#define WALL_PLANT_NORMAL_ALPHA (1.0 / 3.0)\n";
// Shadow casters behind a plane, or less than a world unit past it, are dropped
constexpr const char* kKeepPlaneDefines = "#define KEEP_PLANE 1\n#define KEEP_MARGIN 1.0\n";
// The opaque composite marks the local lights instead of shading the scene with them
constexpr const char* kLightSourcesDefines = "#define LIGHT_SOURCES_VIEW 1\n";

// The water's surface: how many waves it sums, and the game's color combiner, which both of its stages run
const char* WaterShaderDefines() {
    static const std::string defines =
        "#define WAVE_OCTAVES " + std::to_string(kPostFxWaveOctaves) + "\n" + PostFxShaders::kWaterCombiner;
    return defines.c_str();
}

const char* SpecksShaderDefines() {
    static const std::string defines = "#define SPECK_GRID " + std::to_string(kSpeckGrid) + "\n";
    return defines.c_str();
}

const char* OpaqueCompositeFs() {
    static const std::string source = std::string(PostFxShaders::kFallDamp) + PostFxShaders::kSurfaceWetness +
                                      PostFxShaders::kFootprintRead + PostFxShaders::kOpaqueCompositeFs;
    return source.c_str();
}

const char* FootprintFs() {
    static const std::string source = std::string(PostFxShaders::kLatticeNoise) + PostFxShaders::kFootprintFs;
    return source.c_str();
}

const char* WaterChurnShaderDefines() {
    static const std::string defines = std::string("#define CHURN 1\n") + WaterShaderDefines();
    return defines.c_str();
}

const char* WaterFs() {
    static const std::string source =
        std::string(PostFxShaders::kWaterVaryings) + PostFxShaders::kWaterOptics + PostFxShaders::kWaterFs;
    return source.c_str();
}

// ...with waterfalls landing in it
const char* WaterChurnFs() {
    static const std::string source = std::string(PostFxShaders::kWaterVaryings) + PostFxShaders::kWhiteWater +
                                      PostFxShaders::kFallShape + PostFxShaders::kRunningWater +
                                      PostFxShaders::kChurnFs + PostFxShaders::kWaterOptics + PostFxShaders::kWaterFs;
    return source.c_str();
}

const char* FallVs() {
    static const std::string source =
        std::string(PostFxShaders::kSunAround) + PostFxShaders::kFallShape + PostFxShaders::kFallVs;
    return source.c_str();
}

const char* FallFs() {
    static const std::string source = std::string(PostFxShaders::kWhiteWater) + PostFxShaders::kFallShape +
                                      PostFxShaders::kRunningWater + PostFxShaders::kWaterOptics +
                                      PostFxShaders::kFallFs;
    return source.c_str();
}

// Its vertex shader lights it too
const char* FallMistVs() {
    static const std::string source = std::string(PostFxShaders::kNoise) + PostFxShaders::kPreludeCore +
                                      PostFxShaders::kPreludeLights + PostFxShaders::kWhiteWater +
                                      PostFxShaders::kSunAround + PostFxShaders::kAirborneLight +
                                      PostFxShaders::kFallShape + PostFxShaders::kFallMistVs;
    return source.c_str();
}

const char* FallMistFs() {
    static const std::string source =
        std::string(PostFxShaders::kFallShape) + PostFxShaders::kThroughAir + PostFxShaders::kFallMistFs;
    return source.c_str();
}

const char* FallShaderDefines() {
    static const std::string defines = "#define PUFFS " + std::to_string(kFallPuffs) + "\n#define SIDE_PUFFS " +
                                       std::to_string(kFallSidePuffs) + "\n#define ALL_PUFFS " +
                                       std::to_string(kFallAllPuffs) + "\n"
#ifndef USE_OPENGLES
                                       + "#define FRONT_DEPTH_OUT " + std::to_string(kTranslucentDepthBuffer) + "\n"
#endif
        ;
    return defines.c_str();
}

const char* WaterBelowShaderDefines() {
    static const std::string defines = std::string("#define FROM_BELOW 1\n") + WaterShaderDefines();
    return defines.c_str();
}

struct SamplerUnit {
    const char* name;
    int unit;
};

constexpr SamplerUnit kSamplerUnits[] = {
    { "uSceneColor", kUnitScene },
    { "uSource", kUnitScene },
    { "uTex", kUnitScene },
    { "uSceneDepth", kUnitDepth },
    { "uFrontDepth", kUnitFrontDepth },
    { "uTranslucentDepth", kUnitFrontDepth },
    { "uTranslucentSamples", kUnitFrontDepth },
    { "uShadowMap", kUnitShadowMap },
    { "uOpaqueDepth", kUnitOpaqueDepth },
    { "uLightTex", kUnitLight },
    { "uBounceTex", kUnitBounce },
    { "uPointShadowTex", kUnitPointShadow },
    { "uPointShadowMap", kUnitPointShadowMap },
    { "uWindowTex", kUnitWindowLight },
    { "uWindowMap", kUnitWindowMap },
    { "uFogTex", kUnitFog },
    { "uSkyMap", kUnitSkyMap },
    { "uSnowWayMap", kUnitSnowWays },
    { "uGBufferNormal", kUnitGBufferNormal },
    { "uNormalSamples", kUnitGBufferNormal },
    { "uGBufferMaterial", kUnitGBufferMaterial },
    { "uMaterialSamples", kUnitGBufferMaterial },
    { "uGBufferSurfaceNormal", kUnitGBufferSurfaceNormal },
    { "uSurfaceNormalSamples", kUnitGBufferSurfaceNormal },
    { "uGBufferRelief", kUnitGBufferRelief },
    { "uReliefSamples", kUnitGBufferRelief },
    { "uGBufferMotion", kUnitGBufferMotion },
    { "uMotionSamples", kUnitGBufferMotion },
    { "uBloom", kUnitBloom },
    { "uShadowRaw", kUnitShadowRaw },
    { "uKept", kUnitKept },
    { "uWet", kUnitWet },
    { "uNoiseTex", kUnitNoise },
    { "uGroundTex0", kUnitGroundTex0 },
    { "uGroundTex1", kUnitGroundTex1 },
    { "uGroundColor", kUnitGroundColor },
    { "uGroundData", kUnitGroundData },
    { "uGroundKinds", kUnitGroundKinds },
    { "uCorners", kUnitCorners },
    { "uPlantTris", kUnitPlantTris },
    { "uLeafClaims", kUnitLeafClaims },
    { "uLeafKeep", kUnitLeafKeep },
    { "uMossClumps", kUnitMossClumps },
    { "uFlowers", kUnitFlowers },
    { "uFloors", kUnitFloors },
    { "uHeights0", kUnitHeights0 },
    { "uHeights1", kUnitHeights1 },
    { "uGrowth0", kUnitGrowth0 },
    { "uGrowth1", kUnitGrowth1 },
    { "uCloudTex", kUnitCloud },
    { "uTerm0", kUnitTerm0 },
    { "uTerm1", kUnitTerm1 },
    { "uTerm2", kUnitTerm2 },
    { "uTerm3", kUnitTerm3 },
    { "uHistory0", kUnitHistory0 },
    { "uHistory1", kUnitHistory1 },
    { "uHistory2", kUnitHistory2 },
    { "uHistory3", kUnitHistory3 },
    { "uHistoryDepth", kUnitHistoryDepth },
    { "uHistorySurface", kUnitHistorySurface },
    { "uOpaqueImage", kUnitOpaqueImage },
    { "uRunningWater", kUnitRunningWater },
    { "uFallMist", kUnitFallMist },
    { "uFootprints", kUnitFootprints },
    { "uFootprintShade", kUnitFootprintShade },
    { "uWaterTex0", kUnitWaterTex0 },
    { "uWaterTex1", kUnitWaterTex1 },
    { "uWorldImage", kUnitWorldImage },
    { "uTerrainMap", kUnitTerrain },
    { "uTerrainLayers", kUnitTerrainLayers },
    { "uTerrainEdges", kUnitTerrainEdges },
    { "uMistMap", kUnitMistMap },
    { "uAirMap", kUnitAirMap },
    { "uStirMap", kUnitStirMap },
    { "uStirChurn", kUnitStirChurn },
    { "uStirPrev", kUnitStirIn },
    { "uStirPrevChurn", kUnitStirInChurn },
    { "uStirWork", kUnitStirIn },
    { "uStirWorkChurn", kUnitStirInChurn },
    { "uStirPressure", kUnitStirPressure },
    { "uLavaLightMap", kUnitLavaLight },
    { "uLavaShore", kUnitLavaShore },
    { "uLavaCells", kUnitLavaCells },
    { "uLavaChips", kUnitLavaChips },
};

constexpr int kMinShadowMapSize = 512;
constexpr int kMaxShadowMapSize = 8192;
// The near cascade covers this share of the shadow distance, at four times the detail
constexpr float kNearCascadeShare = 0.25f;
constexpr float kMinShadowRadius = 400.0f;
// Where the sun shines into a room, wide enough for all of it: past the map's edge the sun would seem to reach
constexpr float kRoomShadowRadius = 2500.0f;
// Casters this far behind a cascade's box, toward the light, still shadow it
constexpr float kShadowDepthMargin = 4000.0f;
// Each view is centered this far ahead of the camera, as a share of its radius, so less of it lies behind
constexpr float kLightViewLead = 0.6f;
constexpr float kShadowSlopeBias = 1.5f;
constexpr float kShadowConstantBias = 4.0f;

// Under water, how far the game's fog may be squeezed toward the eye
constexpr float kMinUnderwaterVisibility = 0.05f;

constexpr int kSkyMapSize = 1024;
// Lattice values for noise read with one filtered tap; must match NOISE_SIZE in the shaders
constexpr int kNoiseSize = 256;
constexpr int kSkyRain = 0;
constexpr int kSkyLightning = 1;
constexpr float kRainMapRadius = 1500.0f;
constexpr float kLightningMapRadius = 2500.0f;
// How far above and below the area they cover the sky map views reach, so far-off sky objects (the Moon) are clipped
constexpr float kSkyMapDepthRange = 3000.0f;
// The views back up the ways snow comes down: texels and world units (as far as the flakes go) across each, and seconds
// after which ones left from before are of no use
constexpr int kSnowWaySize = 512;
constexpr float kSnowWayRadius = 1000.0f;
constexpr float kSnowWaysKept = 0.5f;

constexpr int kCubeFaces = 6;
constexpr int kPointFaceSize = 512;
// Faces are slightly wider than 90 degrees so filtering near a face's edge stays inside it
constexpr float kPointFaceTanHalfFov = 1.1f;
constexpr float kMinPointShadowFar = 100.0f;
constexpr float kMaxOwnShadowNear = 90.0f; // For a light with a shadowNear of its own
// Depth bias of a point shadow lookup with its near plane this far from the light
constexpr float kPointShadowBias = 0.0002f;
constexpr float kPointShadowBiasNear = 30.0f;

// Mist fainter than this, and halos fainter than their own threshold, are not worth their passes
constexpr float kMinMist = 0.05f;
constexpr float kMinCover = 0.02f;
// How much more the air glows around a light in mist at its usual density
constexpr float kMistHalo = 1.0f;
constexpr float kMinHalo = 0.01f;
// Local lights stand out more in a dim scene. Gauged from the ambient light, which is the same on both sides of a
// shadow edge: at this luma and above they are added as they are, and up to four times stronger below it.
constexpr float kPointGainAmbient = 0.5f;
constexpr float kMaxPointGain = 4.0f;
// Cold white light of a lightning strike at full flash
constexpr float kLightningColor[3] = { 0.8f * 1.6f, 0.87f * 1.6f, 1.0f * 1.6f };
// The blur radius setting is in pixels at this framebuffer height
constexpr float kDofReferenceHeight = 1080.0f;
// Smallest mip level of the scene copy that glossy reflections read (MAX_REFLECTION_LOD in the world shader)
constexpr int kReflectionMipLevels = 6;
// Render targets no effect has drawn into for this long are freed, and allocated again when next needed
constexpr float kIdleTargetSeconds = 5.0f;
// The game framebuffer stays float this long after the lighting last ran, so toggling effects or a frame without the
// lighting doesn't reallocate it
constexpr float kFloatFramebufferLingerSeconds = 2.0f;
// Where the final pass starts easing float light into white. Below it the image shows as drawn.
constexpr float kHighlightKnee = 0.8f;
// Without float light the image can't pass white, so the bloom threshold stops short of it
constexpr float kMaxClippedBloomThreshold = 0.8f;

float Luma(const float c[3]) {
    return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
}

// The camera's forward direction: the far plane's center as seen from the eye, in the row-vector order the
// interpreter builds clipToWorld in
Vec3 ViewForward(const PostFxFrame& frame) {
    const float(*m)[4] = frame.clipToWorld;
    float h[4];
    for (int j = 0; j < 4; j++) {
        h[j] = m[2][j] + m[3][j];
    }
    Vec3 eye = { frame.eye[0], frame.eye[1], frame.eye[2] };
    return Normalize(Sub({ h[0] / h[3], h[1] / h[3], h[2] / h[3] }, eye));
}

// Orthographic view from a direct light (dir points toward it) around the region ahead of the camera, snapped to
// whole texels so shadows don't crawl. Column-major for GLSL. Returns the size of one texel in world units.
float LightViewProj(Vec3 eye, Vec3 forward, const float dir[3], float radius, float depthRange, int mapSize,
                    float m[16]) {
    Vec3 l = Normalize({ dir[0], dir[1], dir[2] });
    float lead = radius * kLightViewLead;
    Vec3 center = { eye.x + forward.x * lead, eye.y + forward.y * lead, eye.z + forward.z * lead };

    // Any up vector works, as long as the light isn't along it
    Vec3 up = std::fabs(l.y) < 0.99f ? Vec3{ 0.0f, 1.0f, 0.0f } : Vec3{ 1.0f, 0.0f, 0.0f };
    Vec3 x = Normalize(Cross(up, l));
    Vec3 y = Cross(l, x);

    float texel = 2.0f * radius / (float)mapSize;
    float cx = std::floor(Dot(center, x) / texel) * texel;
    float cy = std::floor(Dot(center, y) / texel) * texel;
    float cz = Dot(center, l);

    std::fill(m, m + 16, 0.0f);
    m[0] = x.x / radius;
    m[4] = x.y / radius;
    m[8] = x.z / radius;
    m[12] = -cx / radius;
    m[1] = y.x / radius;
    m[5] = y.y / radius;
    m[9] = y.z / radius;
    m[13] = -cy / radius;
    m[2] = -l.x / depthRange;
    m[6] = -l.y / depthRange;
    m[10] = -l.z / depthRange;
    m[14] = cz / depthRange;
    m[15] = 1.0f;
    return texel;
}

// Perspective view from a point light down one cube face axis (+X, -X, +Y, -Y, +Z, -Z), column-major for GLSL
void CubeFaceViewProj(Vec3 eye, int face, float tanHalfFov, float zNear, float zFar, float m[16]) {
    static const Vec3 kForward[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const Vec3 kUp[6] = { { 0, -1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, -1, 0 }, { 0, -1, 0 } };
    Vec3 f = kForward[face];
    Vec3 r = Normalize(Cross(f, kUp[face]));
    Vec3 u = Cross(r, f);

    // Rows of the view matrix, then the projection applied to them
    const float view[3][4] = { { r.x, r.y, r.z, -Dot(r, eye) },
                               { u.x, u.y, u.z, -Dot(u, eye) },
                               { -f.x, -f.y, -f.z, Dot(f, eye) } };
    float a = (zFar + zNear) / (zNear - zFar);
    float b = 2.0f * zFar * zNear / (zNear - zFar);
    for (int col = 0; col < 4; col++) {
        float w = col == 3 ? 1.0f : 0.0f;
        m[col * 4 + 0] = view[0][col] / tanHalfFov;
        m[col * 4 + 1] = view[1][col] / tanHalfFov;
        m[col * 4 + 2] = a * view[2][col] + b * w;
        m[col * 4 + 3] = -view[2][col];
    }
}

float PointShadowNear(const PostFxSettings& s, float ownNear = 0.0f) {
    return ownNear > 0.0f ? std::clamp(ownNear, POSTFX_MIN_POINT_SHADOW_NEAR, kMaxOwnShadowNear)
                          : std::clamp(s.pointShadowNear, POSTFX_MIN_POINT_SHADOW_NEAR, POSTFX_MAX_POINT_SHADOW_NEAR);
}

// The depth bias that spans the same world distance kPointShadowBias does at kPointShadowBiasNear. Perspective depth
// changes by near * far / ((far - near) * z^2) per world unit at distance z, so a nearer near plane needs less of it.
float PointShadowBias(float zNear, float zFar) {
    return kPointShadowBias * (zNear * (zFar - kPointShadowBiasNear)) / (kPointShadowBiasNear * (zFar - zNear));
}

} // namespace

// Whether any of a box may show in a view (column-major clip matrix). A depth-clamped view flattens what lies outside
// its depth range onto it instead of dropping it, so only its sides cull.
bool PostFxBoxVisible(const float m[16], const PostFxBounds& b, bool depthClamped) {
    Vec3 corners[8];
    for (int corner = 0; corner < 8; corner++) {
        corners[corner] = { corner & 1 ? b.max[0] : b.min[0], corner & 2 ? b.max[1] : b.min[1],
                            corner & 4 ? b.max[2] : b.min[2] };
    }
    return PostFxCornersVisible(m, corners, depthClamped);
}

bool PostFxCornersVisible(const float m[16], const Vec3 corners[8], bool depthClamped) {
    int outside[6] = {};
    for (int corner = 0; corner < 8; corner++) {
        const Vec3& p = corners[corner];
        float clip[4];
        for (int row = 0; row < 4; row++) {
            clip[row] = m[row] * p.x + m[4 + row] * p.y + m[8 + row] * p.z + m[12 + row];
        }
        for (int axis = 0; axis < 3; axis++) {
            outside[axis * 2] += clip[axis] < -clip[3];
            outside[axis * 2 + 1] += clip[axis] > clip[3];
        }
    }
    int planes = depthClamped ? 4 : 6;
    return std::none_of(outside, outside + planes, [](int count) { return count == 8; });
}

namespace {

// Whether a sphere may show in the camera's view, tested against the sides of its frustum. viewProj is in the
// interpreter's row-vector order.
bool SphereInView(const float viewProj[4][4], const float center[3], float radius) {
    for (int axis = 0; axis < 2; axis++) {
        for (float sign : { 1.0f, -1.0f }) {
            // The plane clip.w + sign * clip[axis] >= 0
            float plane[4];
            for (int i = 0; i < 4; i++) {
                plane[i] = viewProj[i][3] + sign * viewProj[i][axis];
            }
            float len = std::sqrt(plane[0] * plane[0] + plane[1] * plane[1] + plane[2] * plane[2]);
            float dist = plane[0] * center[0] + plane[1] * center[1] + plane[2] * center[2] + plane[3];
            if (len > 0.0f && dist < -radius * len) {
                return false;
            }
        }
    }
    return true;
}

GLuint CompileStage(GLenum type, const std::string& source, const char* name) {
    GLuint shader = glCreateShader(type);
    const char* src = source.c_str();
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        SPDLOG_ERROR("PostFx: failed to compile {} {} shader:\n{}", name,
                     type == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

struct TextureFormat {
    GLenum format;
    GLenum type;
};

TextureFormat UploadFormat(GLenum internalFormat) {
    switch (internalFormat) {
        case GL_RGBA16F:
            return { GL_RGBA, GL_HALF_FLOAT };
        case GL_R11F_G11F_B10F:
            return { GL_RGB, GL_HALF_FLOAT };
        case GL_RG16F:
            return { GL_RG, GL_HALF_FLOAT };
        case GL_R16F:
            return { GL_RED, GL_HALF_FLOAT };
        case GL_R32F:
            return { GL_RED, GL_FLOAT };
        case GL_RGB8:
            return { GL_RGB, GL_UNSIGNED_BYTE };
        case GL_R8:
            return { GL_RED, GL_UNSIGNED_BYTE };
        case GL_RGBA32UI:
            return { GL_RGBA_INTEGER, GL_UNSIGNED_INT };
        case GL_DEPTH24_STENCIL8:
            return { GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8 };
        case GL_DEPTH_COMPONENT24:
            return { GL_DEPTH_COMPONENT, GL_UNSIGNED_INT };
        default:
            return { GL_RGBA, GL_UNSIGNED_BYTE };
    }
}

void CreateTexture(GLuint& id, GLenum internalFormat, int width, int height, GLint filter) {
    if (id == 0) {
        glGenTextures(1, &id);
    }
    TextureFormat upload = UploadFormat(internalFormat);
    // Integer textures can't be filtered
    if (upload.format == GL_RGBA_INTEGER) {
        filter = GL_NEAREST;
    }
    glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, width, height, 0, upload.format, upload.type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

bool AnyShadowSlot(const int* slots, int count) {
    return std::any_of(slots, slots + count, [](int slot) { return slot >= 0; });
}

void SetEnabled(GLenum cap, GLboolean enabled) {
    if (enabled) {
        glEnable(cap);
    } else {
        glDisable(cap);
    }
}

void SetDepthClamp(bool enabled) {
#ifndef USE_OPENGLES
    SetEnabled(GL_DEPTH_CLAMP, enabled);
#endif
}

// The game framebuffer can hold light brighter than white
bool HoldsFloat(const FramebufferOGL& fb) {
    return fb.color_format != GL_RGB8;
}

bool AnyShadowCastingLight(const PostFxFrame& frame) {
    return std::any_of(frame.pointLights, frame.pointLights + frame.numPointLights,
                       [](const PostFxPointLight& l) { return l.castsShadow != 0; });
}

bool AnyPointLightInView(const PostFxFrame& frame) {
    return std::any_of(frame.pointLights, frame.pointLights + frame.numPointLights, [&](const PostFxPointLight& l) {
        return SphereInView(frame.viewProj, l.pos, PostFxPointReach(l));
    });
}

} // namespace

// What the opaque stage does this frame
struct PostFxOpaquePlan {
    bool sunShadowMap; // Drawn for shadows, haze or mist
    bool pointShadowMaps;
    bool windowMaps;   // Drawn for window light on surfaces or in the air
    bool windowLight;  // Window light reaches surfaces
    bool windowTarget; // The lighting pass has a target for window light, kept while the scene has windows
    bool rainMap;
    bool lightningMap;
    bool sunShadows; // Sun shadows darken the scene, if their map could be drawn
    bool pointLights;
    bool cloudShadows;
    bool wet;      // Wet surfaces are darkened and shine
    bool lighting; // The lighting and composite passes run
    bool sky;      // Clouds or stars are drawn over the sky
    bool cloudSea; // A sea of cloud is drawn below the scene
    bool captureColor;
    bool captureDepth; // Also read by the world stage's reflections
    bool keepImage;    // For TAA, once the opaque world is done

    bool Any() const {
        return sunShadowMap || pointShadowMaps || windowMaps || rainMap || lightningMap || captureDepth || keepImage;
    }
};

static PostFxOpaquePlan PlanOpaqueStage(const PostFxFrame& frame, bool mapsValid, bool windowsInView,
                                        bool footprintsInView, bool lavaInView) {
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    bool debugOpaque = (s.debugView >= POSTFX_DEBUG_SHADOW && s.debugView <= POSTFX_DEBUG_WORLD_POS) ||
                       s.debugView == POSTFX_DEBUG_POINT_LIGHTS || s.debugView == POSTFX_DEBUG_MATERIALS ||
                       s.debugView == POSTFX_DEBUG_LIGHT_SOURCES;

    PostFxOpaquePlan plan{};
    plan.sunShadowMap = PostFxWantsSunShadowMap(params);
    plan.pointLights = s.pointLights && AnyPointLightInView(frame);
    plan.pointShadowMaps = plan.pointLights && s.pointShadows && AnyShadowCastingLight(frame);
    plan.rainMap = PostFxWantsRainMap(params);
    plan.lightningMap = PostFxWantsLightningMap(params);
    plan.windowMaps = PostFxWantsWindowLight(params) && windowsInView;
    plan.windowLight = plan.windowMaps && s.windowLightStrength > 0.0f;
    plan.windowTarget = PostFxWantsWindowLight(params) && s.windowLightStrength > 0.0f;
    plan.sunShadows = s.shadows && params.hasSun;
    bool clouds = PostFxWantsClouds(params);
    plan.cloudShadows = clouds && params.hasSun && s.cloudShadowStrength > 0.0f;
    plan.wet = PostFxWantsRainWetness(params) || PostFxWantsShoreWetness(params) ||
               PostFxOGL::DampingImpacts(frame).count > 0 || s.debugView == POSTFX_DEBUG_WETNESS;
    plan.lighting = plan.sunShadows || plan.cloudShadows || PostFxWantsAo(s) || PostFxWantsBounce(s) ||
                    plan.pointLights || plan.windowLight || plan.lightningMap || params.dimming > 0.0f || mapsValid ||
                    PostFxWantsCaustics(params) || PostFxWantsUnderwater(params) || plan.wet || footprintsInView ||
                    lavaInView || debugOpaque;
    plan.sky = clouds || PostFxWantsStars(params);
    plan.cloudSea = PostFxWantsCloudSea(params);
    plan.captureColor = plan.lighting;
    plan.captureDepth = plan.lighting || plan.sky || plan.cloudSea;
    plan.keepImage = s.taa;
    return plan;
}

// What the world stage does this frame
struct PostFxWorldPlan {
    bool wet;
    bool materials; // Reflections from material maps
    bool haze;
    bool beams;
    bool windowShafts;
    bool roomShafts;   // The sun's, through the openings of a room
    float waterShafts; // Under water, how brightly the sun shows through the waves, 0 for none
    float specks;      // Under water, the share of the specks drifting in it that show, 0 for none
    float snow;        // How thickly snow falls, 0 for none
    bool dust;         // Dust floats indoors, with something to light it
    bool embers;       // Over lava
    bool shimmer;      // Of the hot air over it, and over flames
    float mist;        // 0 when too faint to draw
    bool fallMist;     // Mist where waterfalls land
    float cover;       // Ground cover's density, 0 when there is too little of it to draw
    float coverAmount; // Share of the ground it covers
    float halo;        // Glow around local lights, likewise
    float mistHalo;    // More of it where mist hangs around the lights
    bool fogPass;      // Mist, ground cover, haze and beams, with the halos, at half resolution
    bool mistMap;      // The mist and haze read the floors from the mist map (kMistMapFs)
    bool worldPass;
    bool depthOfField;
    bool bloom;
    bool taa;
    bool fxaa;
    bool sharpen;
    float highlightKnee;  // Where the final pass eases the image into white, 0 when it can't pass white
    float bloomThreshold; // Brightness, relative to white, that glows
    bool run;
    bool needsDepth;
};

// wetValid: the opaque stage kept how wet its surfaces are
// flamesHeatAir: the air over some flame wavers
// floatLight: the game framebuffer holds the lit world, brighter than white where the light is
static PostFxWorldPlan PlanWorldStage(const PostFxFrame& frame, bool shadowsValid, bool windowMapsValid, bool mapsValid,
                                      bool wetValid, bool floatLight, bool lavaAirInView, bool flamesHeatAir) {
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    bool localLights = s.pointLights && frame.numPointLights > 0;
    float mist = s.groundMist ? s.mistDensity : 0.0f;
    float coverAmount = s.groundCover ? std::clamp(s.coverAmount, 0.0f, 1.0f) : 0.0f;
    // Under water only the sun's shafts light the water: the air's light, the halos around local lights included, is
    // seen through its surface, drawn over it
    bool underwater = PostFxWantsUnderwater(params);
    float halo = s.lightHalos && localLights && !underwater ? s.haloStrength : 0.0f;

    PostFxWorldPlan plan{};
    plan.fallMist = PostFxOGL::MistyImpacts(frame).count > 0;
    plan.wet = wetValid;
    plan.materials = mapsValid && frame.specularMaps && s.specularStrength > 0.0f;
    plan.haze = s.haze && s.hazeStrength > 0.0f;
    plan.mist = mist > kMinMist ? mist : 0.0f;
    plan.coverAmount = coverAmount > kMinCover ? coverAmount : 0.0f;
    plan.cover = plan.coverAmount > 0.0f ? std::max(s.coverDensity, 0.0f) : 0.0f;
    plan.halo = halo > kMinHalo ? halo : 0.0f;
    plan.mistHalo = s.lightHalos && localLights && plan.mist > 0.0f ? s.haloStrength * kMistHalo : 0.0f;
    plan.beams = s.beams && s.beamStrength > 0.0f && frame.numBeams > 0;
    plan.windowShafts = windowMapsValid && s.windowShaftStrength > 0.0f;
    plan.roomShafts = shadowsValid && params.roomSun && s.windowShaftStrength > 0.0f;
    plan.waterShafts = underwater && params.hasSun ? std::max(s.underwaterShafts, 0.0f) : 0.0f;
    plan.specks = underwater ? std::clamp(s.underwaterSpecks, 0.0f, 1.0f) : 0.0f;
    // Drawn over the finished image, which debug views show something else in
    bool particles = !underwater && s.debugView == POSTFX_DEBUG_NONE;
    plan.snow = particles ? PostFxSnowfall(params) : 0.0f;
    bool lampsInView = localLights && AnyPointLightInView(frame);
    plan.dust = particles && PostFxWantsDust(params) && (lampsInView || plan.windowShafts);
    plan.embers = particles && lavaAirInView && s.lavaEmbers > 0.0f;
    plan.shimmer = particles && ((lavaAirInView && s.lavaShimmer > 0.0f) || flamesHeatAir);
    bool airLight = !underwater && (plan.mist > 0.0f || plan.cover > 0.0f || plan.haze || plan.beams ||
                                    plan.windowShafts || plan.roomShafts);
    plan.fogPass = airLight || plan.waterShafts > 0.0f || s.debugView == POSTFX_DEBUG_FOG;
    plan.mistMap = airLight && (plan.mist > 0.0f || plan.haze);
    plan.worldPass = plan.wet || plan.materials || plan.fogPass || plan.halo > 0.0f || plan.specks > 0.0f ||
                     plan.snow > 0.0f || plan.fallMist;
    plan.depthOfField = s.depthOfField;
    plan.bloom = s.bloom && s.bloomStrength > 0.0f;
    plan.taa = PostFxWantsJitter(params);
    plan.fxaa = s.fxaa;
    plan.sharpen = s.sharpen && s.sharpness > 0.0f;
    // Without float light, the lighting already eased into white and only what grading and bloom push past it eases
    bool passesWhite = floatLight || plan.worldPass || plan.dust || plan.embers || plan.bloom || s.grading;
    plan.highlightKnee = !passesWhite ? 0.0f : floatLight ? kHighlightKnee : 1.0f;
    plan.bloomThreshold = floatLight ? s.bloomThreshold : std::min(s.bloomThreshold, kMaxClippedBloomThreshold);
    plan.run = floatLight || plan.worldPass || plan.depthOfField || plan.bloom || s.grading || s.vignette || plan.taa ||
               plan.fxaa || plan.sharpen || plan.dust || plan.embers || plan.shimmer ||
               s.debugView == POSTFX_DEBUG_SHADOW_MAP;
    plan.needsDepth = plan.worldPass || plan.depthOfField || plan.taa || plan.dust || plan.embers || plan.shimmer;
    return plan;
}

// The fog and depth of field measure to the front depth (gfx_opengl_postfx_front_depth.cpp)
bool PostFxOGL::WorldStageReadsFrontDepth(const PostFxFrame& frame) const {
    PostFxWorldPlan plan = PlanWorldStage(frame, mShadowsValid, mWindowMapsValid, mMapsValid, mWetValid, mFloatLight,
                                          mLavaAirShown, mFlamesHeatAir);
    const bool surfacesBehindFalls = (plan.wet || plan.materials) && PostFxHasWaterfalls(frame);
    return plan.fogPass || plan.depthOfField || plan.specks > 0.0f || plan.snow > 0.0f || plan.dust || plan.embers ||
           plan.shimmer || plan.fallMist || surfacesBehindFalls;
}

namespace {

// The anisotropic filtering extension is near universal, but still an extension
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT 0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

// Surfaces seen at a grazing angle would otherwise drop to mip levels as small as their most squeezed axis
constexpr float kMaterialMapAnisotropy = 16.0f;

#ifdef USE_OPENGLES
bool HasExtension(const char* name) {
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    for (GLint i = 0; i < count; i++) {
        if (strcmp((const char*)glGetStringi(GL_EXTENSIONS, i), name) == 0) {
            return true;
        }
    }
    return false;
}
#endif

} // namespace

// Sets how far the bound texture's filtering stretches along a squeezed axis, up to what the driver supports
void PostFxSetAnisotropy(float wanted) {
    static const float sMax = [] {
        GLfloat max = 0.0f;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &max);
        // Without the extension the query is an error, which must not be left for a later check to find
        return glGetError() == GL_NO_ERROR ? max : 0.0f;
    }();
    if (sMax >= 1.0f) {
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min(wanted, sMax));
    }
}

PostFxOGL::PostFxOGL(std::vector<FramebufferOGL>& framebuffers)
    : mFrameBuffers(framebuffers), mShadowProgram{ "shadow", PostFxShaders::kShadowVs, PostFxShaders::kShadowFs, 0 },
      mShadowCutoutProgram{ "shadow_cutout", PostFxShaders::kShadowCutoutVs, PostFxShaders::kShadowCutoutFs, 0 },
      mShadowKeepProgram{ "shadow_keep", PostFxShaders::kShadowVs, PostFxShaders::kShadowFs, 0, kKeepPlaneDefines },
      mShadowCutoutKeepProgram{ "shadow_cutout_keep", PostFxShaders::kShadowCutoutVs, PostFxShaders::kShadowCutoutFs, 0,
                                kKeepPlaneDefines },
      mGBufferResolveProgram{ "gbuffer_resolve", PostFxShaders::kFullscreenVs, PostFxShaders::kGBufferResolveFs, 0 },
      mFrontDepthProgram{ "front_depth", PostFxShaders::kFullscreenVs, PostFxShaders::kFrontDepthFs, kCore },
      mFrontDepthMsProgram{ "front_depth_ms", PostFxShaders::kFullscreenVs, PostFxShaders::kFrontDepthFs, kCore,
                            PostFxShaders::kMultisampleDefines },
      mLightingProgram{ "lighting", PostFxShaders::kFullscreenVs, PostFxShaders::kLightingFs,
                        kCore | kShadows | kLights | kPointShadows | kGBuffer | kClouds | kWindows },
      mOpaqueCompositeProgram{ "opaque_composite", PostFxShaders::kFullscreenVs, OpaqueCompositeFs(),
                               kCore | kShadows | kLights | kGBuffer | kWindows | kWater | kTerrain },
      mLightSourcesProgram{ "light_sources", PostFxShaders::kFullscreenVs, OpaqueCompositeFs(),
                            kCore | kShadows | kLights | kGBuffer | kWindows | kWater | kTerrain,
                            kLightSourcesDefines },
      mFogProgram{ "fog", PostFxShaders::kFullscreenVs, FogFs(),
                   kCore | kShadows | kLights | kClouds | kBeams | kWindows | kWater | kAir | kTerrain | kFloors |
                       kCover,
                   FogShaderDefines() },
      mMistMapProgram{ "mist_map", PostFxShaders::kFullscreenVs, PostFxShaders::kMistMapFs,
                       kCore | kWater | kTerrain | kFloors, FogShaderDefines() },
      mAirMapProgram{ "air_map", PostFxShaders::kFullscreenVs, PostFxShaders::kAirMapFs, 0, WindShaderDefines() },
      mStirAdvectProgram{ "stir_advect", PostFxShaders::kFullscreenVs, PostFxShaders::kStirAdvectFs, 0 },
      mStirPressureProgram{ "stir_pressure", PostFxShaders::kFullscreenVs, PostFxShaders::kStirPressureFs, 0 },
      mStirProjectProgram{ "stir_project", PostFxShaders::kFullscreenVs, PostFxShaders::kStirProjectFs, 0 },
      mWorldProgram{ "world", PostFxShaders::kFullscreenVs, PostFxShaders::kWorldFs,
                     kCore | kLights | kGBuffer | kWater | kTrace },
      mDofProgram{ "dof", PostFxShaders::kFullscreenVs, PostFxShaders::kDofFs, kCore },
      mBloomPrefilterProgram{ "bloom_prefilter", PostFxShaders::kFullscreenVs, PostFxShaders::kBloomPrefilterFs, 0 },
      mBloomDownProgram{ "bloom_down", PostFxShaders::kFullscreenVs, PostFxShaders::kBloomDownFs, 0 },
      mBloomUpProgram{ "bloom_up", PostFxShaders::kFullscreenVs, PostFxShaders::kBloomUpFs, 0 },
      mFinalProgram{ "final", PostFxShaders::kFullscreenVs, PostFxShaders::kFinalFs, kCore | kOutput },
      mCopyProgram{ "copy", PostFxShaders::kFullscreenVs, PostFxShaders::kCopyFs, 0 },
      mGroundMapProgram{ "ground_map", PostFxShaders::kGroundMapVs, GroundMapFs(), kTerrain, GrassShaderDefines() },
      mGrassProgram{ "grass", GrassVs(), PostFxShaders::kGrassFs, 0, GrassShaderDefines() },
      mGroundMossProgram{ "ground_moss", GroundMossVs(), PostFxShaders::kGrassFs, 0, GrassShaderDefines() },
      mWallMossProgram{ "wall_moss", WallMossVs(), PostFxShaders::kGrassFs, 0, WallShaderDefines() },
      mWallVinesProgram{ "wall_vines", WallVinesVs(), PostFxShaders::kGrassFs, 0, WallShaderDefines() },
      mWallGrassProgram{ "wall_grass", WallGrassVs(), PostFxShaders::kGrassFs, 0, WallShaderDefines() },
      mFlowerProgram{ "flowers", FlowerVs(), PostFxShaders::kFlowerFs, 0, FlowerShaderDefines() },
      mIceProgram{ "ice", IceVs(), PostFxShaders::kGrassFs, 0, IceShaderDefines() },
      mLeafClaimsProgram{ "leaf_claims", LeafClaimsVs(), PostFxShaders::kLeafClaimsFs, 0, WallShaderDefines() },
      mLeafKeepProgram{ "leaf_keep", LeafKeepVs(), PostFxShaders::kLeafKeepFs, 0, WallShaderDefines() },
      mFloorProgram{ "floor", PostFxShaders::kFloorVs, FloorFs(), 0 },
      mMossClumpMapProgram{ "moss_clump_map", PostFxShaders::kFullscreenVs, MossClumpMapFs(), 0 },
      mGrassCornerProgram{ "grass_corners", PostFxShaders::kFullscreenVs, PostFxShaders::kGrassCornerFs, 0,
                           GrassShaderDefines() },
      mSkyProgram{ "sky", PostFxShaders::kFullscreenVs, PostFxShaders::kSkyFs, kCore | kClouds | kCloudLight,
                   SkyShaderDefines() },
      mCloudSeaProgram{ "cloud_sea", PostFxShaders::kFullscreenVs, PostFxShaders::kCloudSeaFs, kCore | kCloudLight,
                        CloudSeaShaderDefines() },
      mSmoothLightingProgram{ "smooth_lighting", PostFxShaders::kFullscreenVs, PostFxShaders::kSmoothTermsFs,
                              kCore | kTemporal, PostFxShaders::kSmoothLightingDefines },
      mSmoothFogProgram{ "smooth_fog", PostFxShaders::kFullscreenVs, PostFxShaders::kSmoothTermsFs, kCore | kTemporal,
                         PostFxShaders::kSmoothFogDefines },
      mTaaProgram{ "taa", PostFxShaders::kFullscreenVs, PostFxShaders::kTaaFs, kCore | kWater | kTemporal },
      mFxaaProgram{ "fxaa", PostFxShaders::kFullscreenVs, PostFxShaders::kFxaaFs, kCore | kOutput },
      mSharpenProgram{ "sharpen", PostFxShaders::kFullscreenVs, PostFxShaders::kSharpenFs, kCore | kOutput },
      mWaterProgram{ "water", PostFxShaders::kWaterVs, WaterFs(),
                     kCore | kShadows | kLights | kPointShadows | kWater | kTrace, WaterShaderDefines() },
      mWaterBelowProgram{ "water_below", PostFxShaders::kWaterVs, WaterFs(),
                          kCore | kShadows | kLights | kPointShadows | kWater | kTrace, WaterBelowShaderDefines() },
      mSpecksProgram{ "specks", PostFxShaders::kSpecksVs, PostFxShaders::kSpecksFs, kCore | kWater,
                      SpecksShaderDefines() },
      mSnowProgram{ "snow", SnowVs(), SnowFs(), kCore, SnowShaderDefines() }, mDustProgram{ "dust", DustVs(), DustFs(),
                                                                                            kCore,
                                                                                            DustShaderDefines() },
      mWaterChurnProgram{ "water_churn", PostFxShaders::kWaterVs, WaterChurnFs(),
                          kCore | kShadows | kLights | kPointShadows | kWater | kTrace, WaterChurnShaderDefines() },
      mFallProgram{ "fall", FallVs(), FallFs(), kCore | kLights, FallShaderDefines() },
      mFallMistProgram{ "fall_mist", FallMistVs(), FallMistFs(), kCore, FallShaderDefines() },
      mFootprintProgram{ "footprints", PostFxShaders::kFootprintVs, FootprintFs(), kCore },
      mLavaProgram{ "lava", PostFxShaders::kFullscreenVs, LavaFs(), kCore | kGBuffer, LavaShaderDefines() },
      mShimmerFinalProgram{ "final_shimmer", PostFxShaders::kFullscreenVs, ShimmerFinalFs(), kCore | kOutput },
      mLavaEmbersProgram{ "lava_embers", LavaEmbersVs(), LavaEmbersFs(), kCore, LavaShaderDefines() },
      mFlameProgram{ "flame", FlameVs(), FlameFs(), kCore, FlameShaderDefines() },
      mBlastProgram{ "blast", BlastVs(), BlastFs(), kCore, BlastShaderDefines() }, mPrograms{ &mShadowProgram,
                                                                                              &mShadowCutoutProgram,
                                                                                              &mShadowKeepProgram,
                                                                                              &mShadowCutoutKeepProgram,
                                                                                              &mGBufferResolveProgram,
                                                                                              &mFrontDepthProgram,
                                                                                              &mFrontDepthMsProgram,
                                                                                              &mLightingProgram,
                                                                                              &mOpaqueCompositeProgram,
                                                                                              &mLightSourcesProgram,
                                                                                              &mFogProgram,
                                                                                              &mMistMapProgram,
                                                                                              &mAirMapProgram,
                                                                                              &mStirAdvectProgram,
                                                                                              &mStirPressureProgram,
                                                                                              &mStirProjectProgram,
                                                                                              &mWorldProgram,
                                                                                              &mDofProgram,
                                                                                              &mBloomPrefilterProgram,
                                                                                              &mBloomDownProgram,
                                                                                              &mBloomUpProgram,
                                                                                              &mFinalProgram,
                                                                                              &mCopyProgram,
                                                                                              &mGroundMapProgram,
                                                                                              &mGrassProgram,
                                                                                              &mGroundMossProgram,
                                                                                              &mWallMossProgram,
                                                                                              &mWallVinesProgram,
                                                                                              &mWallGrassProgram,
                                                                                              &mFlowerProgram,
                                                                                              &mIceProgram,
                                                                                              &mLeafClaimsProgram,
                                                                                              &mLeafKeepProgram,
                                                                                              &mFloorProgram,
                                                                                              &mMossClumpMapProgram,
                                                                                              &mGrassCornerProgram,
                                                                                              &mSkyProgram,
                                                                                              &mCloudSeaProgram,
                                                                                              &mSmoothLightingProgram,
                                                                                              &mSmoothFogProgram,
                                                                                              &mTaaProgram,
                                                                                              &mFxaaProgram,
                                                                                              &mSharpenProgram,
                                                                                              &mWaterProgram,
                                                                                              &mWaterBelowProgram,
                                                                                              &mSpecksProgram,
                                                                                              &mSnowProgram,
                                                                                              &mDustProgram,
                                                                                              &mWaterChurnProgram,
                                                                                              &mFallProgram,
                                                                                              &mFallMistProgram,
                                                                                              &mFootprintProgram,
                                                                                              &mLavaProgram,
                                                                                              &mShimmerFinalProgram,
                                                                                              &mLavaEmbersProgram,
                                                                                              &mFlameProgram,
                                                                                              &mBlastProgram },
      mStartTime(std::chrono::steady_clock::now()), mDevTools(std::make_unique<PostFxDevTools>()) {
    static_assert(kUnitCount <= 27, "SavedState::boundTextures holds 27 units");
}

// GL objects go with the context, which is gone by the time the backend is deleted
PostFxOGL::~PostFxOGL() = default;

// Found once, on first use: by then the context exists
PostFxCaps PostFxOGL::GetPostFxCaps() {
    static const PostFxCaps caps = [] {
#ifdef USE_OPENGLES
        // Half-float render targets are an extension on GLES 3.0, and an R11F_G11F_B10F one only the float extension
        // allows. The G-buffer's per-target blend and color mask are not in it at all.
        bool floatTargets = HasExtension("GL_EXT_color_buffer_float");
        return PostFxCaps{ floatTargets || HasExtension("GL_EXT_color_buffer_half_float"), false, floatTargets };
#else
        // The post-fx shaders are GLSL 3.30, and the G-buffer needs per-target blending
        GLint major = 0, minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        bool gl33 = major > 3 || (major == 3 && minor >= 3);
        return PostFxCaps{ gl33, gl33, gl33 };
#endif
    }();
    return caps;
}

FramebufferOGL* PostFxOGL::Framebuffer(int fbId) {
    return fbId >= 0 && fbId < (int)mFrameBuffers.size() ? &mFrameBuffers[fbId] : nullptr;
}

void PostFxOGL::ApplyPostFx(int fbId, const PostFxFrame& frame) {
    if (FramebufferOGL* target = Framebuffer(fbId)) {
        Apply(*target, frame);
    }
}

// The G-buffer and float color only go on the game's own framebuffers, not the window's (0)
bool PostFxOGL::BeginPostFxGBuffer(int fbId, float parallaxDepth, bool materialMaps, bool motion) {
    FramebufferOGL* target = fbId > 0 ? Framebuffer(fbId) : nullptr;
    if (target == nullptr || !GetPostFxCaps().gbuffer) {
        return false;
    }
    mParallaxDepth = parallaxDepth;
    return BeginGBuffer(*target, glIsEnabled(GL_BLEND), materialMaps, motion);
}

void PostFxOGL::EndPostFxGBuffer(int fbId) {
    if (FramebufferOGL* target = fbId > 0 ? Framebuffer(fbId) : nullptr) {
        EndGBuffer(*target);
    }
}

void PostFxOGL::SetFramebufferFloat(int fbId, bool enable) {
    if (FramebufferOGL* fb = fbId > 0 ? Framebuffer(fbId) : nullptr) {
        fb->float_color = enable;
    }
}

void PostFxOGL::UploadMaterialMap(const TextureMipLevel* levels, size_t count) {
    if (count == 0 || levels[0].width == 0 || levels[0].height == 0) {
        return;
    }
    for (size_t i = 0; i < count; i++) {
        glTexImage2D(GL_TEXTURE_2D, (GLint)i, GL_RGBA8, levels[i].width, levels[i].height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                     levels[i].rgba);
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, (GLint)count - 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    PostFxSetAnisotropy(kMaterialMapAnisotropy);
}

// Nearest texels: a growth map's kinds are codes, which filtering would blend into other kinds
void PostFxOGL::UploadGrowthMap(const TextureMipLevel& level) {
    if (level.width == 0 || level.height == 0) {
        return;
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, level.width, level.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, level.rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
}

void PostFxOGL::SetMaterialMapWrap(int slot, uint8_t cms, uint8_t cmt) {
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gfx_cm_to_opengl(cms));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gfx_cm_to_opengl(cmt));
    for (int tex = 0; tex < 2; tex++) {
        if (slot == SHADER_NORMAL_TEXTURE(tex)) {
            mNormalMapMirror[tex][0] = (cms & G_TX_MIRROR) != 0;
            mNormalMapMirror[tex][1] = (cmt & G_TX_MIRROR) != 0;
        }
    }
}

void PostFxOGL::SetNormalMapHeights(int tex, const NormalMapHeights& heights) {
    mNormalMapHeights[tex] = heights;
}

bool PostFxOGL::KeepSplitOff(int fbId) {
    FramebufferOGL* source = fbId > 0 ? Framebuffer(fbId) : nullptr;
    if (source == nullptr) {
        return false;
    }
    SavedState saved = SaveState();
    // The game's scissor would cut the blit short
    SetPassState();
    EnsureTarget(mSplitOff, (int)source->width, (int)source->height, { source->color_format }, false);
    CaptureScene(*source, mSplitOff, true, false);
    RestoreState(saved);
    return mSplitOff.complete;
}

void PostFxOGL::DrawSplitOff(int fbId, int splitX) {
    FramebufferOGL* target = fbId > 0 ? Framebuffer(fbId) : nullptr;
    if (target == nullptr || !mSplitOff.complete || mSplitOff.Color().width != (int)target->width ||
        mSplitOff.Color().height != (int)target->height) {
        return;
    }
    SavedState saved = SaveState();
    if (!Ready(mCopyProgram)) {
        RestoreState(saved);
        return;
    }
    EnsureQuad();
    SetPassState();
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, 0, std::max(splitX, 0), (GLsizei)target->height);
    RunCopy(*target, mSplitOff.Color().id);
    // A line between the halves, wide enough to see at any resolution
    int line = std::max((int)target->height / 360, 1);
    glScissor(splitX - line / 2, 0, line, (GLsizei)target->height);
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glDisable(GL_SCISSOR_TEST);
    mDevTools->EndSplit(*this, *target);
    RestoreState(saved);
}

void PostFxOGL::SetDrawUniforms(const ShaderProgram& prg) {
    if (prg.parallaxDepthLocation >= 0) {
        glUniform1f(prg.parallaxDepthLocation, mParallaxDepth);
    }
    for (int tex = 0; tex < 2; tex++) {
        const NormalMapHeights& heights = mNormalMapHeights[tex];
        if (prg.heightRangeLocation[tex] >= 0) {
            glUniform1f(prg.heightRangeLocation[tex], heights.range);
        }
        if (prg.gapLineLocation[tex] >= 0) {
            glUniform1f(prg.gapLineLocation[tex], heights.gapLine);
        }
        if (prg.materialMirrorLocation[tex] >= 0) {
            // A mirrored repeat flips the normal map's image, and the shader flips its tilt back
            const bool* mirror = mNormalMapMirror[tex];
            glUniform2f(prg.materialMirrorLocation[tex], mirror[0] ? 1.0f : 0.0f, mirror[1] ? 1.0f : 0.0f);
        }
    }
}

GLint PostFxOGL::Program::Loc(const char* uniform) {
    auto it = uniforms.find(uniform);
    if (it != uniforms.end()) {
        return it->second;
    }
    GLint loc = glGetUniformLocation(id, uniform);
    uniforms.emplace(uniform, loc);
    return loc;
}

PostFxOGL::SavedState PostFxOGL::SaveState() {
    SavedState s{};
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s.readFbo);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s.drawFbo);
    glGetIntegerv(GL_CURRENT_PROGRAM, &s.program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s.vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s.arrayBuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &s.activeTexture);
    glGetIntegerv(GL_VIEWPORT, s.viewport);
    glGetIntegerv(GL_SCISSOR_BOX, s.scissorBox);
    glGetIntegerv(GL_DEPTH_FUNC, &s.depthFunc);
    glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &s.polygonOffsetFactor);
    glGetFloatv(GL_POLYGON_OFFSET_UNITS, &s.polygonOffsetUnits);
    for (int i = 0; i < kUnitCount; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &s.boundTextures[i]);
    }
    s.blend = glIsEnabled(GL_BLEND);
    s.depthTest = glIsEnabled(GL_DEPTH_TEST);
    s.scissorTest = glIsEnabled(GL_SCISSOR_TEST);
    s.cullFace = glIsEnabled(GL_CULL_FACE);
    s.polygonOffset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
#ifndef USE_OPENGLES
    s.depthClamp = glIsEnabled(GL_DEPTH_CLAMP);
#endif
    glGetBooleanv(GL_DEPTH_WRITEMASK, &s.depthMask);
    return s;
}

void PostFxOGL::RestoreState(const SavedState& s) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s.readFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s.drawFbo);
    glUseProgram(s.program);
    glBindVertexArray(s.vao);
    glBindBuffer(GL_ARRAY_BUFFER, s.arrayBuffer);
    for (int i = 0; i < kUnitCount; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, s.boundTextures[i]);
    }
    glActiveTexture(s.activeTexture);
    glViewport(s.viewport[0], s.viewport[1], s.viewport[2], s.viewport[3]);
    glScissor(s.scissorBox[0], s.scissorBox[1], s.scissorBox[2], s.scissorBox[3]);
    glDepthFunc(s.depthFunc);
    glPolygonOffset(s.polygonOffsetFactor, s.polygonOffsetUnits);
    glDepthMask(s.depthMask);
    // The backend only ever blends this way
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    SetEnabled(GL_BLEND, s.blend);
    SetEnabled(GL_DEPTH_TEST, s.depthTest);
    SetEnabled(GL_SCISSOR_TEST, s.scissorTest);
    SetEnabled(GL_CULL_FACE, s.cullFace);
    SetEnabled(GL_POLYGON_OFFSET_FILL, s.polygonOffset);
    SetDepthClamp(s.depthClamp);
}

// What every fullscreen pass draws with
void PostFxOGL::SetPassState() {
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDepthMask(GL_FALSE);
}

void PostFxOGL::CompileProgram(Program& p) {
    p.compiled = true;
    std::string fsBody = mDevTools->LoadShaderOverride(p.name, &p.overrideMtime);
    if (fsBody.empty()) {
        fsBody = p.fsBody;
    }

    std::string header = std::string(kVersionHeader) + kSharedDefines + "#define MAX_IMPACTS " +
                         std::to_string(kPostFxMaxFallImpacts) + "\n" + p.defines;
    std::string vs = header + p.vsBody;
    std::string fs = header;
    const std::pair<Prelude, const char*> preludes[] = { { kCore, PostFxShaders::kNoise },
                                                         { kCore, PostFxShaders::kPreludeCore },
                                                         { kShadows, PostFxShaders::kPreludeShadows },
                                                         { kLights, PostFxShaders::kPreludeLights },
                                                         { kPointShadows, PostFxShaders::kPreludePointShadows },
                                                         { kGBuffer, PostFxShaders::kPreludeGBuffer },
                                                         { kClouds, PostFxShaders::kPreludeClouds },
                                                         { kCloudLight, PostFxShaders::kPreludeCloudLight },
                                                         { kBeams, PostFxShaders::kPreludeBeams },
                                                         { kWindows, PostFxShaders::kPreludeWindows },
                                                         { kWater, PostFxShaders::kWaterBoxes },
                                                         { kWater, PostFxShaders::kPreludeWater },
                                                         { kAir, PostFxShaders::kAirRead },
                                                         { kTerrain, PostFxShaders::kTerrainRead },
                                                         { kFloors, PostFxShaders::kPreludeFloors },
                                                         { kCover, PostFxShaders::kLatticeNoise },
                                                         { kCover, PostFxShaders::kPreludeCover },
                                                         { kTemporal, PostFxShaders::kPreludeTemporal },
                                                         { kTrace, PostFxShaders::kPreludeTrace },
                                                         { kOutput, PostFxShaders::kPreludeOutput } };
    if (p.preludes & kWindows) {
        fs += WindowShaderDefines();
    }
    for (const auto& [flag, source] : preludes) {
        if (p.preludes & flag) {
            fs += source;
        }
    }
    fs += fsBody;

    GLuint vsId = CompileStage(GL_VERTEX_SHADER, vs, p.name);
    GLuint fsId = CompileStage(GL_FRAGMENT_SHADER, fs, p.name);
    if (vsId == 0 || fsId == 0) {
        glDeleteShader(vsId);
        glDeleteShader(fsId);
        return;
    }

    GLuint program = glCreateProgram();
    glAttachShader(program, vsId);
    glAttachShader(program, fsId);
    glBindAttribLocation(program, 0, "aPos");
    glBindAttribLocation(program, 1, "aUv");
    glBindAttribLocation(program, 2, "aClamp");
    glBindAttribLocation(program, 2, "aUv1");
    glBindAttribLocation(program, 3, "aShade");
    glBindAttribLocation(program, 4, "aLod");
    glLinkProgram(program);
    glDeleteShader(vsId);
    glDeleteShader(fsId);

    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        SPDLOG_ERROR("PostFx: failed to link {}:\n{}", p.name, log);
        glDeleteProgram(program);
        return;
    }

    // Keep the previous program on failure so a bad hot-reload doesn't blank the screen
    if (p.id != 0) {
        glDeleteProgram(p.id);
    }
    p.id = program;
    p.uniforms.clear();

    // Samplers keep their units for the program's lifetime
    glUseProgram(program);
    for (const SamplerUnit& sampler : kSamplerUnits) {
        GLint loc = glGetUniformLocation(program, sampler.name);
        if (loc >= 0) {
            glUniform1i(loc, sampler.unit);
        }
    }
}

// Programs compile the first time a pass needs them. False for one that failed, whose pass is then skipped.
bool PostFxOGL::Ready(Program& p) {
    if (!p.compiled) {
        CompileProgram(p);
    }
    return p.id != 0;
}

void PostFxOGL::EnsureQuad() {
    if (mVao != 0) {
        return;
    }
    glGenVertexArrays(1, &mVao);
    glGenSamplers(1, &mMipSampler);
    glSamplerParameteri(mMipSampler, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glSamplerParameteri(mMipSampler, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glSamplerParameteri(mMipSampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glSamplerParameteri(mMipSampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    // GLES can't filter a depth texture that isn't compared
    glGenSamplers(1, &mRawDepthSampler);
    glSamplerParameteri(mRawDepthSampler, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glSamplerParameteri(mRawDepthSampler, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glSamplerParameteri(mRawDepthSampler, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mMaxTextureSize);
    CreateNoiseTexture();
    CreateCloudTexture();
}

// A random value at each lattice point, repeating, so value noise is one filtered tap instead of four hashes
void PostFxOGL::CreateNoiseTexture() {
    std::vector<uint8_t> values(kNoiseSize * kNoiseSize);
    std::minstd_rand random(1);
    for (uint8_t& value : values) {
        value = (uint8_t)(random() >> 8);
    }
    CreateTexture(mNoise.id, GL_R8, kNoiseSize, kNoiseSize, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, kNoiseSize, kNoiseSize, GL_RED, GL_UNSIGNED_BYTE, values.data());
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    mNoise.width = mNoise.height = kNoiseSize;
}

void PostFxOGL::EnsureCasterBuffers() {
    if (mCasterVao != 0) {
        return;
    }
    glGenVertexArrays(1, &mCasterVao);
    glGenBuffers(1, &mCasterVbo);
    glBindVertexArray(mCasterVao);
    glBindBuffer(GL_ARRAY_BUFFER, mCasterVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

    glGenVertexArrays(1, &mCutoutVao);
    glGenBuffers(1, &mCutoutVbo);
    glBindVertexArray(mCutoutVao);
    glBindBuffer(GL_ARRAY_BUFFER, mCutoutVbo);
    const GLsizei stride = kPostFxCutoutVertexFloats * sizeof(float);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void*)(5 * sizeof(float)));
}

// A render target of the given size with one color texture per format, the first filtered and the rest not
// Its color targets are these formats, and no more
bool PostFxOGL::HasFormats(const Target& t, std::initializer_list<GLenum> colorFormats) {
    size_t used = colorFormats.size();
    return std::equal(colorFormats.begin(), colorFormats.end(), t.colors.begin(),
                      [](GLenum format, const Texture& tex) { return tex.format == format; }) &&
           (used == t.colors.size() || t.colors[used].id == 0);
}

void PostFxOGL::EnsureTarget(Target& t, int width, int height, std::initializer_list<GLenum> colorFormats,
                             bool withDepth) {
    t.lastUsed = Seconds();
    if (t.fbo != 0 && t.Color().width == width && t.Color().height == height && HasFormats(t, colorFormats)) {
        return;
    }
    if (t.fbo == 0) {
        glGenFramebuffers(1, &t.fbo);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);

    GLenum buffers[kMaxColorTargets];
    int count = 0;
    for (GLenum format : colorFormats) {
        Texture& tex = t.colors[count];
        CreateTexture(tex.id, format, width, height, count == 0 ? GL_LINEAR : GL_NEAREST);
        tex.width = width;
        tex.height = height;
        tex.format = format;
        buffers[count] = GL_COLOR_ATTACHMENT0 + count;
        glFramebufferTexture2D(GL_FRAMEBUFFER, buffers[count], GL_TEXTURE_2D, tex.id, 0);
        count++;
    }
    // Targets an earlier format list had past these
    for (size_t i = count; i < t.colors.size(); i++) {
        if (t.colors[i].id != 0) {
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + (GLenum)i, GL_TEXTURE_2D, 0, 0);
            DestroyTexture(t.colors[i]);
        }
    }
    glDrawBuffers(count, buffers);

    if (withDepth) {
        // The game framebuffer's depth format, which a depth blit has to match
        CreateTexture(t.depth.id, GL_DEPTH24_STENCIL8, width, height, GL_NEAREST);
        t.depth.width = width;
        t.depth.height = height;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, t.depth.id, 0);
    }

    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    t.complete = status == GL_FRAMEBUFFER_COMPLETE;
    if (!t.complete) {
        SPDLOG_ERROR("PostFx: incomplete framebuffer 0x{:x}", status);
    }
}

void PostFxOGL::EnsureDepthAtlas(DepthAtlas& atlas, int width, int height, const char* what) {
    atlas.lastUsed = Seconds();
    if (atlas.fbo != 0 && atlas.map.width == width && atlas.map.height == height) {
        return;
    }
    if (atlas.fbo == 0) {
        glGenFramebuffers(1, &atlas.fbo);
    }
    CreateTexture(atlas.map.id, GL_DEPTH_COMPONENT24, width, height, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    atlas.map.width = width;
    atlas.map.height = height;
    glBindFramebuffer(GL_FRAMEBUFFER, atlas.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, atlas.map.id, 0);
    const GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    atlas.complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!atlas.complete) {
        SPDLOG_ERROR("PostFx: {} {}x{} could not be allocated", what, width, height);
    }
}

void PostFxOGL::DestroyTexture(Texture& tex) {
    if (tex.id != 0) {
        glDeleteTextures(1, &tex.id);
    }
    tex = {};
}

void PostFxOGL::DestroyTarget(Target& t) {
    if (t.fbo == 0) {
        return;
    }
    glDeleteFramebuffers(1, &t.fbo);
    for (Texture& tex : t.colors) {
        DestroyTexture(tex);
    }
    DestroyTexture(t.depth);
    t = {};
}

void PostFxOGL::DestroyDepthAtlas(DepthAtlas& atlas) {
    if (atlas.fbo == 0) {
        return;
    }
    glDeleteFramebuffers(1, &atlas.fbo);
    DestroyTexture(atlas.map);
    atlas = {};
}

void PostFxOGL::DestroyGBuffer() {
    if (mGBufferResolveFbo == 0) {
        return;
    }
    glDeleteFramebuffers(1, &mGBufferResolveFbo);
    mGBufferResolveFbo = 0;
    for (int i = 0; i < kGBufferTargets; i++) {
        DestroyTexture(mGBuffer[i]);
        if (mGBufferMsaa[i] != 0) {
            glDeleteTextures(1, &mGBufferMsaa[i]);
            mGBufferMsaa[i] = 0;
        }
    }
    mGBufferSamples = 0;
    mGBufferCheckedFbo = 0;
    mGBufferValid = false;
}

float PostFxOGL::Seconds() const {
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - mStartTime).count();
}

// Called by the backend once a frame, whether or not the frame used post-fx
void PostFxOGL::ReleaseIdleTargets() {
    float now = Seconds();
    auto idle = [now](float lastUsed) { return now - lastUsed > kIdleTargetSeconds; };
    auto release = [&](Target& t) {
        if (t.fbo != 0 && idle(t.lastUsed)) {
            DestroyTarget(t);
        }
    };
    for (Target* t : { &mOpaqueScene, &mWorldScene,   &mLighting,        &mLit,
                       &mFog,         &mFallMist,     &mMistMap,         &mAirMap,
                       &mPingA,       &mPingB,        &mGroundMap,       &mFloorMap,
                       &mCornerMap,   &mMossClumpMap, &mLeafClaims,      &mLeafKeep,
                       &mOpaqueCopy,  &mGraded,       &mAntiAliased,     &mStir[0],
                       &mStir[1],     &mStirWork,     &mStirPressure[0], &mStirPressure[1],
                       &mFrontDepth,  &mSplitOff,     &mWaterBehind,     &mPressed }) {
        release(*t);
    }
    for (Target& t : mBloomChain) {
        release(t);
    }
    for (History* h : { &mLightingHistory, &mFogHistory, &mTaaHistory }) {
        for (Target& t : h->targets) {
            release(t);
        }
    }
    for (DepthAtlas* atlas :
         { &mShadowAtlas, &mPointShadowAtlas, &mSkyAtlas, &mSnowWayAtlas, &mWarmAtlas, &mWindowAtlas }) {
        if (atlas->fbo != 0 && idle(atlas->lastUsed)) {
            DestroyDepthAtlas(*atlas);
        }
    }
    if (mGBufferResolveFbo != 0 && idle(mGBufferLastUsed)) {
        DestroyGBuffer();
    }
    if (mTranslucentDepthSamples != 0 && !mTranslucentDepthActive && idle(mTranslucentDepthLastUsed)) {
        DestroyTranslucentDepth();
    }
}

bool PostFxOGL::WantsFloatGameFramebuffer() {
    return mLightingLastRun >= 0.0f && Seconds() - mLightingLastRun < kFloatFramebufferLingerSeconds;
}

// Copies the framebuffer's color and depth, resolving it when it is multisampled
void PostFxOGL::CaptureScene(const FramebufferOGL& source, Target& dest, bool color, bool depth) {
    GLbitfield mask = (color ? GL_COLOR_BUFFER_BIT : 0) | (depth ? GL_DEPTH_BUFFER_BIT : 0);
    if (mask == 0) {
        return;
    }
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dest.fbo);
    glBlitFramebuffer(0, 0, source.width, source.height, 0, 0, dest.Color().width, dest.Color().height, mask,
                      GL_NEAREST);
}

// The whole atlas is cleared at once and redrawn every frame. Keeping part of it from the last frame would have a
// tile-based GPU load and store the entire texture, which costs far more than drawing the views again.
void PostFxOGL::BeginDepthPass(const DepthAtlas& atlas, bool clampDepth) {
    glBindFramebuffer(GL_FRAMEBUFFER, atlas.fbo);
    glViewport(0, 0, atlas.map.width, atlas.map.height);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(kShadowSlopeBias, kShadowConstantBias);
    SetDepthClamp(clampDepth);
}

// Aims drawing at one square view of the atlas
void PostFxOGL::BeginDepthView(int x, int y, int size) {
    glViewport(x, y, size, size);
}

void PostFxOGL::EndDepthPass() {
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
}

// Uploads this frame's captured casters once for every shadow pass that draws them
void PostFxOGL::UploadCasters(const PostFxFrame& frame) {
    EnsureCasterBuffers();
    glBindBuffer(GL_ARRAY_BUFFER, mCasterVbo);
    glBufferData(GL_ARRAY_BUFFER, frame.casterVertCount * 3 * sizeof(float), frame.casterTris, GL_STREAM_DRAW);
    if (frame.cutoutVertCount > 0) {
        glBindBuffer(GL_ARRAY_BUFFER, mCutoutVbo);
        glBufferData(GL_ARRAY_BUFFER, frame.cutoutVertCount * kPostFxCutoutVertexFloats * sizeof(float),
                     frame.cutoutVerts, GL_STREAM_DRAW);
    }
}

// Draws nothing with the uploaded casters. The sun's shadow map takes milliseconds longer to draw on Apple's GPUs when
// it is the first to use them in a frame, most likely as the driver then stores and reloads that large map midway.
void PostFxOGL::WarmCasters(const PostFxFrame& frame) {
    bool solid = frame.casterVertCount > 0;
    Program& p = solid ? mShadowProgram : mShadowCutoutProgram;
    EnsureDepthAtlas(mWarmAtlas, 1, 1, "warm-up map");
    if ((!solid && frame.cutoutVertCount == 0) || !Ready(p) || !mWarmAtlas.complete) {
        return;
    }
    static const float kNowhere[16] = {}; // Every corner lands on one point
    BeginDepthPass(mWarmAtlas, false);
    glUseProgram(p.id);
    glUniformMatrix4fv(p.Loc("uLightViewProj"), 1, GL_FALSE, kNowhere);
    glBindVertexArray(solid ? mCasterVao : mCutoutVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    EndDepthPass();
}

// Draws the runs of vertices handed to it, joining runs that follow each other into one draw call
class RunDrawer {
  public:
    void Add(size_t first, size_t count) {
        if (mCount > 0 && first == mFirst + mCount) {
            mCount += count;
            return;
        }
        Flush();
        mFirst = first;
        mCount = count;
    }

    void Flush() {
        if (mCount > 0) {
            glDrawArrays(GL_TRIANGLES, (GLint)mFirst, (GLsizei)mCount);
            mCount = 0;
        }
    }

  private:
    size_t mFirst = 0;
    size_t mCount = 0;
};

// Solid casters, then alpha-tested ones texture by texture, into the current depth view, skipping what lies outside
// it. A point light skips camera-facing billboards and only sees solid front faces, so a light set inside a model (a
// lamp post, a brazier) isn't blocked by it. With a keep plane (xyz, w), only what lies on its positive side casts.
void PostFxOGL::DrawCasters(const PostFxFrame& frame, const PostFxCasterView& view) {
    const float* viewProj = view.viewProj;
    const float* keepPlane = view.keepPlane;
    bool pointLight = view.pointLight, depthClamped = view.depthClamped;
    Program& solidProgram = keepPlane != nullptr ? mShadowKeepProgram : mShadowProgram;
    Program& cutoutProgram = keepPlane != nullptr ? mShadowCutoutKeepProgram : mShadowCutoutProgram;
    if (!Ready(solidProgram)) {
        return;
    }
    glUseProgram(solidProgram.id);
    glUniformMatrix4fv(solidProgram.Loc("uLightViewProj"), 1, GL_FALSE, viewProj);
    if (keepPlane != nullptr) {
        glUniform4fv(solidProgram.Loc("uKeepPlane"), 1, keepPlane);
    }
    glBindVertexArray(mCasterVao);
    SetEnabled(GL_CULL_FACE, pointLight);
    RunDrawer solid;
    size_t chunkCount = pointLight ? frame.pointCasterChunkCount : frame.casterChunkCount;
    for (size_t i = 0; i < chunkCount; i++) {
        const PostFxCasterChunk& chunk = frame.casterChunks[i];
        if (PostFxBoxVisible(viewProj, chunk.bounds, depthClamped)) {
            solid.Add(chunk.firstVert, chunk.vertCount);
        }
    }
    solid.Flush();
    glDisable(GL_CULL_FACE);

    if (frame.cutoutBatchCount == 0 || !Ready(cutoutProgram)) {
        return;
    }
    glUseProgram(cutoutProgram.id);
    glUniformMatrix4fv(cutoutProgram.Loc("uLightViewProj"), 1, GL_FALSE, viewProj);
    if (keepPlane != nullptr) {
        glUniform4fv(cutoutProgram.Loc("uKeepPlane"), 1, keepPlane);
    }
    glBindVertexArray(mCutoutVao);
    RunDrawer cutouts;
    uint32_t boundTexture = 0;
    for (size_t i = 0; i < frame.cutoutBatchCount; i++) {
        const PostFxCutoutBatch& batch = frame.cutoutBatches[i];
        if ((pointLight && batch.billboard) || !PostFxBoxVisible(viewProj, batch.bounds, depthClamped)) {
            continue;
        }
        if (batch.textureId != boundTexture) {
            cutouts.Flush();
            BindTexture(kUnitScene, batch.textureId);
            boundTexture = batch.textureId;
        }
        cutouts.Add(batch.firstVert, batch.vertCount);
    }
    cutouts.Flush();
}

void PostFxOGL::RenderShadowMap(const PostFxFrame& frame) {
    mShadowsValid = false;
    int size = std::clamp(frame.params->settings.shadowMapSize, kMinShadowMapSize,
                          std::min(kMaxShadowMapSize, (int)mMaxTextureSize / kCascades));
    EnsureDepthAtlas(mShadowAtlas, size * kCascades, size, "shadow map");
    if ((frame.casterVertCount == 0 && frame.cutoutBatchCount == 0) || !mShadowAtlas.complete) {
        return;
    }

    Vec3 eye = { frame.eye[0], frame.eye[1], frame.eye[2] };
    Vec3 forward = ViewForward(frame);
    float farRadius = frame.params->roomSun ? kRoomShadowRadius
                                            : std::max(frame.params->settings.shadowDistance * 0.5f, kMinShadowRadius);
    const float radii[kCascades] = { farRadius * kNearCascadeShare, farRadius };

    BeginDepthPass(mShadowAtlas, true);
    for (int c = 0; c < kCascades; c++) {
        mShadowTexelWorld[c] = LightViewProj(eye, forward, frame.params->lightDir, radii[c],
                                             radii[c] + kShadowDepthMargin, size, mLightViewProj[c]);
        BeginDepthView(c * size, 0, size);
        DrawCasters(frame, { .viewProj = mLightViewProj[c], .depthClamped = true });
    }
    EndDepthPass();
    mShadowsValid = true;
}

// One perspective view per cube face for every shadowed light in view, rendered into its row of the atlas
void PostFxOGL::RenderPointShadowMaps(const PostFxFrame& frame) {
    EnsureDepthAtlas(mPointShadowAtlas, kPointFaceSize * kCubeFaces, kPointFaceSize * POSTFX_MAX_POINT_SHADOWS,
                     "point shadow map");
    if (!mPointShadowAtlas.complete) {
        return;
    }

    // Unlike the sun's cascades, these clip at the near plane: a torch's own bracket must not shadow it
    BeginDepthPass(mPointShadowAtlas, false);
    int slot = 0;
    for (int i = 0; i < frame.numPointLights && slot < POSTFX_MAX_POINT_SHADOWS; i++) {
        const PostFxPointLight& light = frame.pointLights[i];
        float reach = PostFxPointReach(light);
        if (!light.castsShadow || !SphereInView(frame.viewProj, light.pos, reach)) {
            continue;
        }
        Vec3 pos = { light.pos[0], light.pos[1], light.pos[2] };
        float zNear = PointShadowNear(frame.params->settings, light.shadowNear);
        float zFar = std::max(reach, kMinPointShadowFar);
        for (int face = 0; face < kCubeFaces; face++) {
            float* m = mPointFaceViewProj[slot * kCubeFaces + face];
            CubeFaceViewProj(pos, face, kPointFaceTanHalfFov, zNear, zFar, m);
            BeginDepthView(face * kPointFaceSize, slot * kPointFaceSize, kPointFaceSize);
            DrawCasters(frame, { .viewProj = m, .pointLight = true });
        }
        mPointShadowBias[slot] = PointShadowBias(zNear, zFar);
        mPointShadowShown[slot] = light.shadowShown;
        mPointShadowSlot[i] = slot++;
    }
    EndDepthPass();
}

// Where rain and snow fall (straight down) and what the lightning strike lights, each into its half of the sky map
void PostFxOGL::RenderSkyMaps(const PostFxFrame& frame, bool rain, bool lightning) {
    mRainMapValid = false;
    mLightningMapValid = false;
    EnsureDepthAtlas(mSkyAtlas, kSkyMapSize * 2, kSkyMapSize, "sky map");
    if (!mSkyAtlas.complete) {
        return;
    }

    Vec3 eye = { frame.eye[0], frame.eye[1], frame.eye[2] };
    Vec3 forward = ViewForward(frame);
    // The game's renderer clamps depth instead of clipping, which would flatten the sky's contents onto these maps
    BeginDepthPass(mSkyAtlas, false);
    if (rain) {
        const float up[3] = { 0.0f, 1.0f, 0.0f };
        LightViewProj(eye, forward, up, kRainMapRadius, kSkyMapDepthRange, kSkyMapSize, mSkyViewProj[kSkyRain]);
        BeginDepthView(kSkyRain * kSkyMapSize, 0, kSkyMapSize);
        DrawCasters(frame, { .viewProj = mSkyViewProj[kSkyRain] });
        mRainMapValid = true;
    }
    if (lightning) {
        LightViewProj(eye, forward, frame.params->lightningDir, kLightningMapRadius, kSkyMapDepthRange, kSkyMapSize,
                      mSkyViewProj[kSkyLightning]);
        BeginDepthView(kSkyLightning * kSkyMapSize, 0, kSkyMapSize);
        DrawCasters(frame, { .viewProj = mSkyViewProj[kSkyLightning] });
        mLightningMapValid = true;
    }
    EndDepthPass();
}

// Where snow gets to that the wind and its gusts blow in under roofs: views back up along each of the ways it comes
// down (SnowWay), one of them drawn anew each frame
void PostFxOGL::RenderSnowWays(const PostFxFrame& frame) {
    bool stale = mSnowWayAtlas.fbo == 0 || Seconds() - mSnowWayAtlas.lastUsed > kSnowWaysKept;
    EnsureDepthAtlas(mSnowWayAtlas, kSnowWaySize * kSnowWays, kSnowWaySize, "snow map");
    if (!mSnowWayAtlas.complete) {
        return;
    }
    mSnowWaysDrawn = stale ? 0 : mSnowWaysDrawn;
    int way = mSnowWaysDrawn < kSnowWays ? mSnowWaysDrawn : (int)(mFrame % kSnowWays);
    float speed[3];
    SnowWay(frame.params->settings, way, speed);
    const float up[3] = { -speed[0], -speed[1], -speed[2] };
    LightViewProj({ frame.eye[0], frame.eye[1], frame.eye[2] }, {}, up, kSnowWayRadius, kSkyMapDepthRange, kSnowWaySize,
                  mSnowWayViewProj[way]);
    glEnable(GL_SCISSOR_TEST); // The others stay as they are
    glScissor(way * kSnowWaySize, 0, kSnowWaySize, kSnowWaySize);
    BeginDepthPass(mSnowWayAtlas, false);
    BeginDepthView(way * kSnowWaySize, 0, kSnowWaySize);
    DrawCasters(frame, { .viewProj = mSnowWayViewProj[way] });
    EndDepthPass();
    glDisable(GL_SCISSOR_TEST);
    mSnowWaysDrawn = std::max(mSnowWaysDrawn, way + 1);
}

void PostFxOGL::SetSnowWayUniforms(Program& p) {
    glUniformMatrix4fv(p.Loc("uSnowWayViewProj"), kSnowWays, GL_FALSE, &mSnowWayViewProj[0][0]);
    glUniform1i(p.Loc("uSnowWaysDrawn"), mSnowWaysDrawn);
    BindTexture(kUnitSnowWays, mSnowWayAtlas.map.id);
}

// No depth map from an earlier frame is read this frame
void PostFxOGL::ResetShadowInputs() {
    mShadowsValid = false;
    mLightningMapValid = false;
    mRainMapValid = false;
    mWindowMapsValid = false;
    std::fill(std::begin(mPointShadowSlot), std::end(mPointShadowSlot), -1);
}

// Every depth map this frame's lighting reads, drawn from the captured casters
void PostFxOGL::RenderShadowInputs(const PostFxFrame& frame, const PostFxOpaquePlan& plan) {
    if (!(plan.sunShadowMap || plan.pointShadowMaps || plan.windowMaps || plan.rainMap || plan.lightningMap) ||
        !Ready(mShadowProgram)) {
        return;
    }
    UploadCasters(frame);
    if (plan.rainMap || plan.lightningMap) {
        RenderSkyMaps(frame, plan.rainMap, plan.lightningMap);
    }
    if (PostFxSnowfall(*frame.params) > 0.0f) {
        RenderSnowWays(frame);
    }
    if (plan.sunShadowMap) {
        if (!mRainMapValid && !mLightningMapValid) {
            WarmCasters(frame); // The sky maps' draws do as well
        }
        RenderShadowMap(frame);
    }
    if (plan.pointShadowMaps) {
        RenderPointShadowMaps(frame);
    }
    if (plan.windowMaps) {
        RenderWindowMaps(frame);
    }
}

#ifndef USE_OPENGLES
// Called mid-frame by the backend, so the bindings it relies on are put back. True when the G-buffer was rebuilt.
bool PostFxOGL::EnsureGBuffer(int width, int height, uint32_t samples) {
    if (mGBufferResolveFbo != 0 && mGBuffer[0].width == width && mGBuffer[0].height == height &&
        mGBufferSamples == samples) {
        return false;
    }
    GLint boundTexture, boundFbo;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &boundTexture);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &boundFbo);

    if (mGBufferResolveFbo == 0) {
        glGenFramebuffers(1, &mGBufferResolveFbo);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, mGBufferResolveFbo);
    // Normals smooth enough to light by need more than 8 bits, and motion, a share of the view, floats
    const GLenum formats[kGBufferTargets] = { GL_RGBA8, GL_RGBA8, GL_RGB10_A2, GL_RG8, GL_RG16F };
    for (int i = 0; i < kGBufferTargets; i++) {
        CreateTexture(mGBuffer[i].id, formats[i], width, height, GL_NEAREST);
        mGBuffer[i].width = width;
        mGBuffer[i].height = height;
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, mGBuffer[i].id, 0);
        if (samples > 1) {
            if (mGBufferMsaa[i] == 0) {
                glGenTextures(1, &mGBufferMsaa[i]);
            }
            glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, mGBufferMsaa[i]);
            glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, (GLsizei)samples, formats[i], width, height, GL_TRUE);
        } else if (mGBufferMsaa[i] != 0) {
            glDeleteTextures(1, &mGBufferMsaa[i]);
            mGBufferMsaa[i] = 0;
        }
    }
    const GLenum buffers[kGBufferTargets] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2,
                                              GL_COLOR_ATTACHMENT3, GL_COLOR_ATTACHMENT4 };
    glDrawBuffers(kGBufferTargets, buffers);
    mGBufferSamples = samples;

    glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
    glBindTexture(GL_TEXTURE_2D, (GLuint)boundTexture);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)boundFbo);
    return true;
}

// G-buffer attachments 1 to 5 of the framebuffer bound for drawing
void PostFxOGL::AttachGBuffer(bool attach) {
    for (int i = 0; i < kGBufferTargets; i++) {
        GLenum attachment = GL_COLOR_ATTACHMENT1 + i;
        if (mGBufferSamples > 1) {
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D_MULTISAMPLE,
                                   attach ? mGBufferMsaa[i] : 0, 0);
        } else {
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, attachment, GL_TEXTURE_2D, attach ? mGBuffer[i].id : 0, 0);
        }
    }
}

// G-buffer values are data, never mixed with what is behind them
void PostFxOGL::DisableGBufferBlend() {
    for (int i = 1; i <= kGBufferTargets; i++) {
        glDisablei(GL_BLEND, i);
    }
}

void PostFxOGL::OnBlendEnabled() {
    if (mGBufferActive) {
        DisableGBufferBlend();
    }
}

void PostFxOGL::SetPostFxGBufferWrite(bool enable) {
    if (mGBufferActive) {
        for (int i = 1; i <= kGBufferTargets; i++) {
            glColorMaski(i, enable, enable, enable, enable);
        }
    }
}

bool PostFxOGL::BeginGBuffer(const FramebufferOGL& target, bool blending, bool materialMaps, bool motion) {
    mGBufferValid = false;
    mGBufferMaps = materialMaps;
    mGBufferMotion = motion;
    if (target.fbo == 0) {
        return false;
    }
    mGBufferLastUsed = Seconds();
    bool rebuilt = EnsureGBuffer((int)target.width, (int)target.height, target.msaa_level);
    // Whether the pair attaches only changes when either side is rebuilt
    bool checked = !rebuilt && mGBufferCheckedFbo == target.fbo;
    if (checked && !mGBufferAttaches) {
        return false;
    }

    GLint drawFbo;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.fbo);
    AttachGBuffer(true);
    if (!checked) {
        mGBufferCheckedFbo = target.fbo;
        mGBufferAttaches = glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    bool complete = mGBufferAttaches;
    if (complete) {
        // Without maps on screen their targets are left out, which spares every opaque pixel three writes, and the
        // motion target without TAA
        GLenum buffers[kGBufferTargets + 1] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2,
                                                GL_COLOR_ATTACHMENT3, GL_COLOR_ATTACHMENT4, GL_COLOR_ATTACHMENT5 };
        if (!materialMaps) {
            buffers[1] = buffers[2] = buffers[4] = GL_NONE;
        }
        if (!motion) {
            buffers[5] = GL_NONE;
        }
        glDrawBuffers(kGBufferTargets + 1, buffers);
        GLboolean scissor = glIsEnabled(GL_SCISSOR_TEST);
        glDisable(GL_SCISSOR_TEST);
        const GLfloat none[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        for (int i = 1; i <= kGBufferTargets; i++) {
            glColorMaski(i, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glClearBufferfv(GL_COLOR, i, none);
        }
        SetEnabled(GL_SCISSOR_TEST, scissor);
        if (blending) {
            DisableGBufferBlend();
        }
    } else {
        SPDLOG_ERROR("PostFx: G-buffer could not be attached to the game framebuffer");
        AttachGBuffer(false);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)drawFbo);
    mGBufferActive = complete;
    return complete;
}

// Multisampled G-buffer targets keep one of each pixel's samples: they hold codes, which averaging would corrupt
void PostFxOGL::ResolveGBuffer(const FramebufferOGL& target) {
    SavedState saved = SaveState();
    EnsureQuad();
    if (Ready(mGBufferResolveProgram)) {
        SetPassState();
        glUseProgram(mGBufferResolveProgram.id);
        const int units[kGBufferTargets] = { kUnitGBufferNormal, kUnitGBufferMaterial, kUnitGBufferSurfaceNormal,
                                             kUnitGBufferRelief, kUnitGBufferMotion };
        for (int i = 0; i < kGBufferTargets; i++) {
            glActiveTexture(GL_TEXTURE0 + units[i]);
            glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, mGBufferMsaa[i]);
        }
        DrawFullscreen(mGBufferResolveFbo, (int)target.width, (int)target.height);
        for (int unit : units) {
            glActiveTexture(GL_TEXTURE0 + unit);
            glBindTexture(GL_TEXTURE_2D_MULTISAMPLE, 0);
        }
        mGBufferValid = true;
    }
    RestoreState(saved);
}

void PostFxOGL::EndGBuffer(const FramebufferOGL& target) {
    if (!mGBufferActive) {
        return;
    }
    mGBufferActive = false;
    for (int i = 1; i <= kGBufferTargets; i++) {
        glColorMaski(i, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    mGBufferValid = mGBufferSamples <= 1;
    if (mGBufferSamples > 1) {
        ResolveGBuffer(target);
    }

    GLint drawFbo;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, target.fbo);
    AttachGBuffer(false);
    const GLenum buffer = GL_COLOR_ATTACHMENT0;
    glDrawBuffers(1, &buffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)drawFbo);
}
#else
// GLES 3.0 has no per-target color masks or blending for the G-buffer
bool PostFxOGL::BeginGBuffer(const FramebufferOGL& target, bool blending, bool materialMaps, bool motion) {
    return false;
}

void PostFxOGL::EndGBuffer(const FramebufferOGL& target) {
}

void PostFxOGL::OnBlendEnabled() {
}

void PostFxOGL::SetPostFxGBufferWrite(bool enable) {
}
#endif

void PostFxOGL::SetViewUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams* params = frame.params;
    glUseProgram(p.id);
    glUniformMatrix4fv(p.Loc("uViewProj"), 1, GL_FALSE, &frame.viewProj[0][0]);
    glUniformMatrix4fv(p.Loc("uClipToWorld"), 1, GL_FALSE, &frame.clipToWorld[0][0]);
    glUniform3fv(p.Loc("uEye"), 1, frame.eye);
    glUniform4f(p.Loc("uViewport"), (float)frame.viewport[0], (float)frame.viewport[1], (float)frame.viewport[2],
                (float)frame.viewport[3]);
    glUniform2f(p.Loc("uTexSize"), (float)mWidth, (float)mHeight);
    glUniform1f(p.Loc("uFogMul"), frame.fogMul);
    glUniform1f(p.Loc("uFogOffset"), frame.fogOffset);
    glUniform3fv(p.Loc("uFogColor"), 1, frame.fogColor);
    glUniform1f(p.Loc("uTime"), mTime);
    glUniform1i(p.Loc("uFrame"), (GLint)mFrame);
    glUniform1i(p.Loc("uDebugView"), params->settings.debugView);
    Vec3 light = Normalize({ params->lightDir[0], params->lightDir[1], params->lightDir[2] });
    glUniform3f(p.Loc("uLightDir"), light.x, light.y, light.z);
    glUniform3fv(p.Loc("uLightColor"), 1, params->lightColor);
    glUniform3fv(p.Loc("uAmbientColor"), 1, params->ambientColor);
    glUniform3fv(p.Loc("uSceneLightColor"), 1, params->sceneLightColor);
    glUniform1f(p.Loc("uHasSun"), params->hasSun ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uRoomSun"), params->roomSun ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uOpenSky"), params->openSky ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uDimming"), std::clamp(params->dimming, 0.0f, 1.0f));
}

void PostFxOGL::SetShadowUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams* params = frame.params;
    glUniformMatrix4fv(p.Loc("uLightViewProj"), kCascades, GL_FALSE, &mLightViewProj[0][0]);
    glUniform1f(p.Loc("uShadowSoftness"), params->settings.shadowSoftness);
    glUniform1fv(p.Loc("uShadowTexel"), kCascades, mShadowTexelWorld);
    glUniform1f(p.Loc("uShadowsValid"), mShadowsValid ? 1.0f : 0.0f);
    glUniformMatrix4fv(p.Loc("uSkyViewProj"), 2, GL_FALSE, &mSkyViewProj[0][0]);
    glUniform1f(p.Loc("uRainMapValid"), mRainMapValid ? 1.0f : 0.0f);
    glUniform3fv(p.Loc("uLightningDir"), 1, params->lightningDir);
    glUniform1f(p.Loc("uLightningFlash"), mLightningMapValid ? params->lightningFlash : 0.0f);
    BindTexture(kUnitShadowMap, mShadowAtlas.map.id);
    BindTexture(kUnitSkyMap, mSkyAtlas.map.id);
}

void PostFxOGL::SetGBufferUniforms(Program& p, const PostFxFrame& frame) {
    glUniform1f(p.Loc("uGBufferValid"), mMapsValid ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uSurfaceNormalsValid"), mSurfaceNormalsValid ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uNormalMapStrength"), frame.params->settings.normalMapStrength);
    glUniform1f(p.Loc("uSpecularStrength"), frame.params->settings.specularStrength);
    BindTexture(kUnitGBufferNormal, mGBuffer[0].id);
    BindTexture(kUnitGBufferMaterial, mGBuffer[1].id);
    BindTexture(kUnitGBufferSurfaceNormal, mGBuffer[2].id);
    BindTexture(kUnitGBufferRelief, mGBuffer[3].id);
}

float PointGain(const PostFxParams& params) {
    float ambient = std::max(Luma(params.ambientColor), 1e-3f);
    return std::clamp(kPointGainAmbient / ambient, 1.0f, kMaxPointGain);
}

void PostFxOGL::SetPointLightUniforms(Program& p, const PostFxFrame& frame) {
    float pos[POSTFX_MAX_POINT_LIGHTS * 3], color[POSTFX_MAX_POINT_LIGHTS * 3], radius[POSTFX_MAX_POINT_LIGHTS];
    float range[POSTFX_MAX_POINT_LIGHTS], halo[POSTFX_MAX_POINT_LIGHTS], lamp[POSTFX_MAX_POINT_LIGHTS];
    int count = frame.params->settings.pointLights ? frame.numPointLights : 0;
    for (int i = 0; i < count; i++) {
        const PostFxPointLight& light = frame.pointLights[i];
        std::copy(light.pos, light.pos + 3, pos + i * 3);
        std::copy(light.color, light.color + 3, color + i * 3);
        radius[i] = light.radius;
        range[i] = PostFxPointRange(light);
        halo[i] = std::max(light.halo, 0.0f);
        lamp[i] = std::max(light.lampRadius, 0.0f);
    }
    glUniform1i(p.Loc("uPointCount"), count);
    glUniform1f(p.Loc("uPointStrength"), frame.params->settings.pointLightStrength);
    glUniform1i(p.Loc("uPointFalloff"), frame.params->settings.pointFalloff);
    if (count == 0) {
        return;
    }
    glUniform3fv(p.Loc("uPointPos"), count, pos);
    glUniform3fv(p.Loc("uPointColor"), count, color);
    glUniform1fv(p.Loc("uPointRadius"), count, radius);
    glUniform1fv(p.Loc("uPointRange"), count, range);
    glUniform1fv(p.Loc("uPointHalo"), count, halo);
    glUniform1fv(p.Loc("uPointLamp"), count, lamp);
    glUniform1iv(p.Loc("uPointSlot"), count, mPointShadowSlot);
    glUniform1f(p.Loc("uPointGain"), PointGain(*frame.params));
}

// This frame's shadow maps of the local lights, for programs with kPointShadows
void PostFxOGL::SetPointShadowUniforms(Program& p) {
    BindTexture(kUnitPointShadowMap, mPointShadowAtlas.map.id);
    if (!AnyShadowSlot(mPointShadowSlot, POSTFX_MAX_POINT_LIGHTS)) {
        return;
    }
    glUniformMatrix4fv(p.Loc("uPointFaceViewProj"), POSTFX_MAX_POINT_SHADOWS * kCubeFaces, GL_FALSE,
                       &mPointFaceViewProj[0][0]);
    glUniform1fv(p.Loc("uPointShadowBias"), POSTFX_MAX_POINT_SHADOWS, mPointShadowBias);
    glUniform1fv(p.Loc("uPointShadowShown"), POSTFX_MAX_POINT_SHADOWS, mPointShadowShown);
}

// The game's directional lights, for the maps where no sky lights the scene
void PostFxOGL::SetRoomLightUniforms(Program& p, const PostFxParams& params) {
    int count = params.settings.roomLight > 0.0f ? std::clamp(params.numRoomLights, 0, POSTFX_MAX_ROOM_LIGHTS) : 0;
    glUniform1i(p.Loc("uRoomLightCount"), count);
    glUniform1f(p.Loc("uRoomLight"), params.settings.roomLight);
    if (count == 0) {
        return;
    }
    float dir[POSTFX_MAX_ROOM_LIGHTS * 3], color[POSTFX_MAX_ROOM_LIGHTS * 3];
    for (int i = 0; i < count; i++) {
        const PostFxRoomLight& light = params.roomLights[i];
        std::copy(light.dir, light.dir + 3, dir + i * 3);
        std::copy(light.color, light.color + 3, color + i * 3);
    }
    glUniform3fv(p.Loc("uRoomLightDir"), count, dir);
    glUniform3fv(p.Loc("uRoomLightColor"), count, color);
}

void PostFxOGL::SetWaterUniforms(Program& p, const PostFxParams& params) {
    int numWater = std::clamp(params.numWaterPlanes, 0, POSTFX_MAX_WATER_PLANES);
    float rects[POSTFX_MAX_WATER_PLANES * 4];
    float heights[POSTFX_MAX_WATER_PLANES];
    float waves[POSTFX_MAX_WATER_PLANES * 2];
    for (int i = 0; i < numWater; i++) {
        const PostFxWaterPlane& w = params.waterPlanes[i];
        rects[i * 4 + 0] = w.minX;
        rects[i * 4 + 1] = w.minZ;
        rects[i * 4 + 2] = w.maxX;
        rects[i * 4 + 3] = w.maxZ;
        heights[i] = w.y;
        PostFxWaves shape = PostFxWavesFor(params.settings.waveHeight, PostFxWaveScale(w));
        waves[i * 2 + 0] = shape.amp;
        waves[i * 2 + 1] = shape.k;
    }
    glUniform1i(p.Loc("uNumWater"), numWater);
    if (numWater > 0) {
        glUniform4fv(p.Loc("uWaterRect"), numWater, rects);
        glUniform1fv(p.Loc("uWaterY"), numWater, heights);
        glUniform2fv(p.Loc("uWaterWaves"), numWater, waves);
    }
    glUniform1f(p.Loc("uCaustics"), PostFxWantsCaustics(params) ? params.settings.waterCaustics : 0.0f);
    glUniform1f(p.Loc("uCausticsHanded"), mCausticsHanded ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uCausticShore"), params.settings.causticShore);
    glUniform1f(p.Loc("uWaveTime"), mWaveClock);
    glUniform1f(p.Loc("uClarity"), std::max(params.settings.waterClarity, 1.0f));
}

void PostFxOGL::SetWaterUniforms(Program& p, const PostFxFrame& frame) {
    SetWaterUniforms(p, *frame.params);
    SetUnderwaterUniforms(p, frame);
}

// The water the eye is in, which the view under water is seen through
void PostFxOGL::SetUnderwaterUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxParams& params = *frame.params;
    bool under = PostFxWantsUnderwater(params);
    glUniform1f(p.Loc("uUnderwater"), under ? 1.0f : 0.0f);
    if (under) {
        float visibility = std::max(params.settings.underwaterVisibility, kMinUnderwaterVisibility);
        glUniform3fv(p.Loc("uWaterColor"), 1, params.underwater.color);
        glUniform1f(p.Loc("uWaterHalfway"), std::max(params.underwater.fogHalfway * visibility, 1.0f));
        glUniform1f(p.Loc("uWaterVisibility"), visibility);
        glUniform1f(p.Loc("uWaterFogMul"), frame.sceneFogMul);
        glUniform1f(p.Loc("uWaterFogOffset"), frame.sceneFogOffset);
    }
}

void PostFxOGL::BindTexture(int unit, GLuint texture) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
}

void PostFxOGL::BindFullscreen(GLuint fbo, int width, int height) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, width, height);
    glBindVertexArray(mVao);
}

// Replaces all of fbo's color. Clearing it first spares a tiled GPU loading the old contents into its tiles.
void PostFxOGL::DrawFullscreen(GLuint fbo, int width, int height) {
    BindFullscreen(fbo, width, height);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

// Blends over fbo's color
void PostFxOGL::BlendFullscreen(GLuint fbo, int width, int height, GLenum srcFactor, GLenum dstFactor) {
    BindFullscreen(fbo, width, height);
    glEnable(GL_BLEND);
    glBlendFunc(srcFactor, dstFactor);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDisable(GL_BLEND);
}

// How strongly the opaque stage lights with the windows, 0 when the plan leaves them out
static float PlannedWindowStrength(const PostFxFrame& frame, const PostFxOpaquePlan& plan) {
    return plan.windowLight ? frame.params->settings.windowLightStrength : 0.0f;
}

// As the composite reads them, given the uniforms it is set up with
PostFxOGL::LightingTermsUsed PostFxOGL::UsedLightingTerms(const PostFxFrame& frame,
                                                          const PostFxOpaquePlan& plan) const {
    const PostFxSettings& s = frame.params->settings;
    return { .bounce = PostFxWantsAo(s) || PostFxWantsBounce(s),
             .pointShadows = plan.pointLights && AnyShadowSlot(mPointShadowSlot, frame.numPointLights),
             .windows = LitWindowCount(PlannedWindowStrength(frame, plan)) > 0 };
}

// The local lights the opaque stage shades with, with their shadow atlas rows; none when the plan leaves them out
void PostFxOGL::SetPlannedPointLights(Program& p, const PostFxFrame& frame, const PostFxOpaquePlan& plan) {
    glUniform1i(p.Loc("uAnyPointShadow"), UsedLightingTerms(frame, plan).pointShadows);
    if (!plan.pointLights) {
        glUniform1i(p.Loc("uPointCount"), 0);
        return;
    }
    SetPointLightUniforms(p, frame);
}

// The windows the opaque stage lights surfaces with; none when the plan leaves them out
void PostFxOGL::SetPlannedWindows(Program& p, const PostFxFrame& frame, const PostFxOpaquePlan& plan) {
    SetWindowUniforms(p, PlannedWindowStrength(frame, plan));
}

// Shadows, ambient occlusion and bounce light at half resolution
void PostFxOGL::RunLightingPass(const PostFxFrame& frame, const PostFxOpaquePlan& plan) {
    const PostFxSettings& s = frame.params->settings;
    Program& p = mLightingProgram;
    BindTexture(kUnitScene, mOpaqueScene.Color().id);
    BindTexture(kUnitDepth, mOpaqueScene.depth.id);
    SetViewUniforms(p, frame);
    SetShadowUniforms(p, frame);
    SetGBufferUniforms(p, frame);
    SetPlannedPointLights(p, frame, plan);
    SetPlannedWindows(p, frame, plan);
    SetCloudUniforms(p, frame);
    if (plan.pointLights) {
        SetPointShadowUniforms(p);
    }
    glUniform1f(p.Loc("uShadowsOn"), plan.sunShadows && mShadowsValid ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uAoOn"), PostFxWantsAo(s) ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uBounceOn"), PostFxWantsBounce(s) ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uAoRadius"), s.aoRadius);
    // Noise that changes every frame, which the frames blended together average out
    glUniform1f(p.Loc("uFrameNoise"), s.smoothEffects || PostFxWantsJitter(*frame.params) ? 1.0f : 0.0f);
    DrawFullscreen(mLighting.fbo, mLighting.Color().width, mLighting.Color().height);
}

// Blurs the lighting terms up to full resolution, lights each pixel with the local lights and applies it all to the
// opaque world
void PostFxOGL::RunOpaqueComposite(GLuint fbo, int width, int height, const PostFxFrame& frame,
                                   const PostFxOpaquePlan& plan, const Target& terms, bool floatTarget) {
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    Program& p = OpaqueCompositeProgram(s);
    BindTexture(kUnitLight, terms.colors[0].id);
    BindTexture(kUnitBounce, terms.colors[1].id);
    BindTexture(kUnitPointShadow, terms.colors[2].id);
    BindTexture(kUnitWindowLight, terms.colors[3].id);
    SetViewUniforms(p, frame);
    SetGBufferUniforms(p, frame);
    SetPlannedPointLights(p, frame, plan);
    SetPlannedWindows(p, frame, plan);
    float flash = mLightningMapValid ? params.lightningFlash * s.lightningStrength : 0.0f;
    SetRoomLightUniforms(p, params);
    glUniform3f(p.Loc("uLightningLight"), kLightningColor[0] * flash, kLightningColor[1] * flash,
                kLightningColor[2] * flash);
    glUniform3fv(p.Loc("uLightningDir"), 1, params.lightningDir);
    bool shadows = (plan.sunShadows && mShadowsValid) || plan.cloudShadows;
    glUniform1f(p.Loc("uShadowStrength"), shadows ? s.shadowStrength : 0.0f);
    glUniform1f(p.Loc("uAoStrength"), s.ssao ? s.aoStrength : 0.0f);
    glUniform1f(p.Loc("uBounceStrength"), s.bounceLight ? s.bounceStrength : 0.0f);
    glUniform1f(p.Loc("uFloatTarget"), floatTarget ? 1.0f : 0.0f);
    SetWaterUniforms(p, frame);
    SetWetnessUniforms(p, frame, plan.wet);
    SetFootprintUniforms(p);
    if (s.debugView == POSTFX_DEBUG_LIGHT_SOURCES) {
        glUniform3fv(p.Loc("uDebugLightColors"), POSTFX_MAX_POINT_LIGHTS, &kPostFxDebugLightColors[0][0]);
        float shadowNear[POSTFX_MAX_POINT_LIGHTS];
        for (int i = 0; i < frame.numPointLights; i++) {
            shadowNear[i] = PointShadowNear(s, frame.pointLights[i].shadowNear);
        }
        glUniform1fv(p.Loc("uPointShadowNear"), frame.numPointLights, shadowNear);
    }
    DrawFullscreen(fbo, width, height);
}

// What decides how wet a surface is (kSurfaceWetness)
void PostFxOGL::SetWetnessUniforms(Program& p, const PostFxFrame& frame, bool on) {
    const PostFxSettings& s = frame.params->settings;
    glUniform1f(p.Loc("uWetOn"), on ? 1.0f : 0.0f);
    if (!on) {
        return;
    }
    glUniform1f(p.Loc("uWetness"), s.wetSurfaces ? frame.params->wetness : 0.0f);
    glUniform1f(p.Loc("uPuddleAmount"), s.puddleAmount);
    SetShadowUniforms(p, frame);
    SetFallDampUniforms(p, frame);
    SetTerrainUniforms(p);
}

PostFxOGL::Program& PostFxOGL::OpaqueCompositeProgram(const PostFxSettings& s) {
    return s.debugView == POSTFX_DEBUG_LIGHT_SOURCES ? mLightSourcesProgram : mOpaqueCompositeProgram;
}

void PostFxOGL::RunCopy(const FramebufferOGL& target, GLuint source) {
    glUseProgram(mCopyProgram.id);
    BindTexture(kUnitScene, source);
    DrawFullscreen(target.fbo, target.width, target.height);
}

// Whether this GPU rounds down when it writes the float format, which GPUs differ on. Measured once.
bool PostFxOGL::FloatWritesRoundDown(GLenum format) {
    if (mFloatRoundsDown < 0 && Ready(mCopyProgram)) {
        mFloatRoundsDown = MeasureFloatRounding(format) ? 1 : 0;
    }
    return mFloatRoundsDown == 1;
}

// Draws a value three quarters of the way between two of R11F's steps (1/128 apart above 0.5) and reads it back
bool PostFxOGL::MeasureFloatRounding(GLenum format) {
    const float value = 0.5f + 0.75f / 128.0f;
    const float texel[4] = { value, value, value, 1.0f };
    GLuint source = 0, dest = 0, fbo = 0;
    GLint scene = 0; // The caller's, which its pass is about to read
    glActiveTexture(GL_TEXTURE0 + kUnitScene);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &scene);
    glGenTextures(1, &source);
    glBindTexture(GL_TEXTURE_2D, source);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, 1, 1, 0, GL_RGBA, GL_FLOAT, texel);
    CreateTexture(dest, format, 1, 1, GL_NEAREST);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dest, 0);

    glUseProgram(mCopyProgram.id);
    BindTexture(kUnitScene, source);
    DrawFullscreen(fbo, 1, 1);
    float written[4] = {};
    glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, written);

    glDeleteFramebuffers(1, &fbo);
    glDeleteTextures(1, &source);
    glDeleteTextures(1, &dest);
    BindTexture(kUnitScene, (GLuint)scene);
    bool roundsDown = written[0] < 0.5f + 0.5f / 128.0f;
    SPDLOG_INFO("PostFx: float target writes {} ({} for {})", roundsDown ? "round down" : "round to nearest",
                written[0], value);
    return roundsDown;
}

void PostFxOGL::RunOpaqueStage(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan) {
    RenderShadowInputs(frame, plan);
    if (plan.captureDepth) {
        ShadeOpaqueWorld(target, frame, plan);
    }
    if (plan.keepImage) {
        KeepOpaqueImage(target);
    }
}

// Lights the opaque world and draws the sky over it
void PostFxOGL::ShadeOpaqueWorld(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan) {
    // Scene copies match the game framebuffer's format, which a multisample resolve needs
    EnsureTarget(mOpaqueScene, mWidth, mHeight, { target.color_format }, true);
    if (!mOpaqueScene.complete) {
        return;
    }
    CaptureScene(target, mOpaqueScene, plan.captureColor, plan.captureDepth);
    if (plan.lighting) {
        LightOpaqueWorld(target, frame, plan);
    }
    if (plan.sky) {
        RunSkyPass(target, frame);
    }
    if (plan.cloudSea) {
        RunCloudSeaPass(target, frame);
    }
}

// Shadows, ambient occlusion, bounce light and local lights, applied to the opaque world
void PostFxOGL::LightOpaqueWorld(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan) {
    if (!Ready(mLightingProgram) || !Ready(OpaqueCompositeProgram(frame.params->settings))) {
        return;
    }
    // View depth needs a half float; the terms blurred with it don't. Window light gets a target of its own while
    // the scene has windows.
    int halfWidth = std::max(mWidth / 2, 1), halfHeight = std::max(mHeight / 2, 1);
    if (plan.windowTarget) {
        EnsureTarget(mLighting, halfWidth, halfHeight, { GL_RGBA16F, GL_RGBA8, GL_RGBA8, GL_RGBA8 }, false);
    } else {
        EnsureTarget(mLighting, halfWidth, halfHeight, { GL_RGBA16F, GL_RGBA8, GL_RGBA8 }, false);
    }
    if (!mLighting.complete) {
        return;
    }
    RunLightingPass(frame, plan);
    DrawFootprints(frame);
    DrawLitWorld(target, frame, plan, SmoothLighting(frame, UsedLightingTerms(frame, plan)));
    // The game framebuffer stays float while the lighting keeps running, and now holds this frame's light
    mLightingLastRun = mTime;
    mFloatLight = HoldsFloat(target);
}

// The composite draws beside the lit world the share of its light that reflections leave on top and how wet it is,
// which the game framebuffer has no channels for, so it draws into mLit and is copied back
void PostFxOGL::DrawLitWorld(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxOpaquePlan& plan,
                             const Target& terms) {
    if (plan.wet) {
        EnsureTarget(mLit, mWidth, mHeight, { target.color_format, GL_RG8, GL_RGBA8 }, false);
    } else {
        EnsureTarget(mLit, mWidth, mHeight, { target.color_format, GL_RG8 }, false);
    }
    const bool lava = mLavaShown && Ready(mLavaProgram);
    mCausticsHanded = mLit.complete && Ready(mCopyProgram);
    if (mCausticsHanded) {
        RunOpaqueComposite(mLit.fbo, mWidth, mHeight, frame, plan, terms, HoldsFloat(target));
        if (lava) {
            DrawLava(mLit.fbo, mWidth, mHeight, frame, terms);
        }
        RunCopy(target, mLit.Color().id);
        mKeptValid = true;
        mWetValid = plan.wet;
    } else {
        RunOpaqueComposite(target.fbo, (int)target.width, (int)target.height, frame, plan, terms, HoldsFloat(target));
        if (lava) {
            DrawLava(target.fbo, (int)target.width, (int)target.height, frame, terms);
        }
    }
}

// Mist, ground cover, volumetric sun light and the glow of local lights in the air, at half resolution into mFog
void PostFxOGL::RunFog(const PostFxFrame& frame, const PostFxWorldPlan& plan) {
    const PostFxSettings& s = frame.params->settings;
    Program& p = mFogProgram;
    BindTexture(kUnitDepth, FrontDepth());
    BindTexture(kUnitMistMap, mMistMap.Color().id);
    SetViewUniforms(p, frame);
    SetFloorUniforms(p, frame);
    SetCoverUniforms(p, frame);
    SetShadowUniforms(p, frame);
    SetPointLightUniforms(p, frame);
    glUniform1f(p.Loc("uMist"), plan.mist);
    glUniform1f(p.Loc("uMistHeight"), std::max(s.mistHeight, 1.0f));
    glUniform1f(p.Loc("uCover"), plan.cover);
    glUniform1f(p.Loc("uCoverAmount"), plan.coverAmount);
    glUniform1f(p.Loc("uCoverHeight"), std::max(s.coverHeight, 1.0f));
    glUniform1f(p.Loc("uCoverWisps"), std::clamp(s.coverWisps, 0.0f, 1.0f));
    glUniform1f(p.Loc("uLedgeFade"), std::clamp(s.ledgeFade, 0.0f, PostFxTerrainMap::kEdgeReach));
    glUniform1f(p.Loc("uCornerPooling"), std::max(s.cornerPooling, 0.0f));
    glUniform1f(p.Loc("uCornerReach"), std::clamp(s.cornerReach, 0.0f, PostFxTerrainMap::kEdgeReach));
    glUniform1f(p.Loc("uHalo"), plan.halo);
    glUniform1f(p.Loc("uMistHalo"), plan.mistHalo);
    glUniform1f(p.Loc("uHaze"), plan.haze ? s.hazeStrength : 0.0f);
    glUniform1f(p.Loc("uRoomShafts"), plan.roomShafts ? s.windowShaftStrength : 0.0f);
    SetCloudUniforms(p, frame);
    glUniform1i(p.Loc("uBeamCount"), 0);
    if (plan.beams) {
        SetBeamUniforms(p, frame);
    }
    SetLavaLightUniforms(p, frame, 1.0f);
    SetWindowUniforms(p, plan.windowShafts ? s.windowShaftStrength : 0.0f);
    glUniform1f(p.Loc("uShafts"), plan.waterShafts);
    DrawFullscreen(mFog.fbo, mFog.Color().width, mFog.Color().height);
}

// Material and wet reflections and water, with the fog laid over them. Returns the texture it drew.
GLuint PostFxOGL::RunWorldPass(const PostFxFrame& frame, const PostFxWorldPlan& plan, GLuint source, GLuint fog,
                               Target& dest) {
    const PostFxParams& params = *frame.params;
    const PostFxSettings& s = params.settings;
    Program& p = mWorldProgram;
    BindTexture(kUnitScene, source);
    if (plan.materials) {
        // Rougher material reflections read the scene from smaller, blurrier mip levels
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, kReflectionMipLevels);
        glGenerateMipmap(GL_TEXTURE_2D);
        glBindSampler(kUnitScene, mMipSampler);
    }
    BindTexture(kUnitDepth, mWorldScene.depth.id);
    BindTexture(kUnitOpaqueDepth, mOpaqueScene.depth.id);
    BindTexture(kUnitFrontDepth, FrontDepth());
    BindTexture(kUnitFog, fog);
    BindTexture(kUnitFallMist, plan.fallMist ? mFallMist.Color().id : 0);
    BindTexture(kUnitKept, mKeptValid ? mLit.colors[1].id : 0);
    BindTexture(kUnitWet, plan.wet ? mLit.colors[2].id : 0);
    SetViewUniforms(p, frame);
    SetGBufferUniforms(p, frame);
    glUniform1f(p.Loc("uKeptValid"), mKeptValid ? 1.0f : 0.0f);
    bool inlineHalo = plan.halo > 0.0f && !plan.fogPass;
    if (inlineHalo) {
        SetPointLightUniforms(p, frame);
    }
    glUniform1f(p.Loc("uInlineHalo"), inlineHalo ? plan.halo : 0.0f);
    glUniform1f(p.Loc("uFogOn"), plan.fogPass ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uFallMistOn"), plan.fallMist ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uMaterialsOn"), plan.materials ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uShownValid"), mShownThroughFallsValid ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uWetOn"), plan.wet ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uRain"), params.rain);
    glUniform1f(p.Loc("uSpecks"), plan.specks);
    SetWaterUniforms(p, frame);
    DrawFullscreen(dest.fbo, mWidth, mHeight);
    glBindSampler(kUnitScene, 0);
    return dest.Color().id;
}

GLuint PostFxOGL::RunDof(const PostFxFrame& frame, GLuint source, Target& dest) {
    const PostFxSettings& s = frame.params->settings;
    Program& p = mDofProgram;
    BindTexture(kUnitScene, source);
    BindTexture(kUnitDepth, FrontDepth());
    SetViewUniforms(p, frame);
    glUniform1f(p.Loc("uFocusDistance"), frame.params->focusDistance);
    glUniform1f(p.Loc("uFocusRange"), s.dofFocusRange);
    glUniform1f(p.Loc("uMaxRadius"), s.dofStrength * (float)frame.viewport[3] / kDofReferenceHeight);
    DrawFullscreen(dest.fbo, mWidth, mHeight);
    return dest.Color().id;
}

// Puts an image in mPingA, unless it is there already, for something to be drawn over it
void PostFxOGL::CopyToPing(GLuint image) {
    if (image != mPingA.Color().id) {
        glUseProgram(mCopyProgram.id);
        BindTexture(kUnitScene, image);
        DrawFullscreen(mPingA.fbo, mWidth, mHeight);
    }
}

// The bright parts of the image, blurred down a chain of halved targets and added back up it
GLuint PostFxOGL::RunBloom(GLuint source, float threshold) {
    BindTexture(kUnitScene, source);
    glUseProgram(mBloomPrefilterProgram.id);
    glUniform1f(mBloomPrefilterProgram.Loc("uThreshold"), threshold);
    DrawFullscreen(mBloomChain[0].fbo, mBloomChain[0].Color().width, mBloomChain[0].Color().height);

    glUseProgram(mBloomDownProgram.id);
    for (size_t i = 1; i < mBloomChain.size(); i++) {
        BindTexture(kUnitScene, mBloomChain[i - 1].Color().id);
        DrawFullscreen(mBloomChain[i].fbo, mBloomChain[i].Color().width, mBloomChain[i].Color().height);
    }

    glUseProgram(mBloomUpProgram.id);
    for (size_t i = mBloomChain.size() - 1; i > 0; i--) {
        BindTexture(kUnitScene, mBloomChain[i].Color().id);
        const Texture& dest = mBloomChain[i - 1].Color();
        BlendFullscreen(mBloomChain[i - 1].fbo, dest.width, dest.height, GL_ONE, GL_ONE);
    }
    return mBloomChain[0].Color().id;
}

// Whether a pass drawing into fbo is the last one, into the game framebuffer, whose format it dithers for
void PostFxOGL::SetOutputUniforms(Program& p, const FramebufferOGL& target, GLuint fbo) {
    bool roundsDown = HoldsFloat(target) && FloatWritesRoundDown(target.color_format);
    glUseProgram(p.id); // Measuring it may have used another
    glUniform1f(p.Loc("uLastPass"), fbo == target.fbo ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uFloatTarget"), HoldsFloat(target) ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uRoundsDown"), roundsDown ? 1.0f : 0.0f);
}

// Bloom, grading and vignette, drawn into fbo, which has the game framebuffer's size
void PostFxOGL::RunFinal(const FramebufferOGL& target, GLuint fbo, const PostFxFrame& frame,
                         const PostFxWorldPlan& plan, GLuint source, GLuint bloom) {
    const PostFxSettings& s = frame.params->settings;
    const bool shimmer = plan.shimmer && Ready(mShimmerFinalProgram);
    Program& p = shimmer ? mShimmerFinalProgram : mFinalProgram;
    BindTexture(kUnitScene, source);
    BindTexture(kUnitBloom, bloom);
    // The shadow map debug view reads raw depths, which a compare-mode texture won't give
    bool rawShadow = s.debugView == POSTFX_DEBUG_SHADOW_MAP && mShadowAtlas.map.id != 0;
    BindTexture(kUnitShadowRaw, rawShadow ? mShadowAtlas.map.id : 0);
    glBindSampler(kUnitShadowRaw, rawShadow ? mRawDepthSampler : 0);
    SetViewUniforms(p, frame);
    if (shimmer) {
        SetShimmerUniforms(p, frame);
    }
    glUniform1f(p.Loc("uBloomOn"), bloom != 0 ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uBloomStrength"), s.bloomStrength);
    glUniform1f(p.Loc("uGradingOn"), s.grading ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uExposure"), s.exposure);
    glUniform1f(p.Loc("uContrast"), s.contrast);
    glUniform1f(p.Loc("uSaturation"), s.saturation);
    glUniform1f(p.Loc("uWarmth"), s.warmth);
    glUniform1f(p.Loc("uVignetteOn"), s.vignette ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uVignetteStrength"), s.vignetteStrength);
    glUniform1f(p.Loc("uHighlightKnee"), plan.highlightKnee);
    SetOutputUniforms(p, target, fbo);
    DrawFullscreen(fbo, target.width, target.height);
    glBindSampler(kUnitShadowRaw, 0);
}

// The final pass into the game framebuffer, through FXAA and sharpening when they're on. Each pass draws into the next
// one's source, the last into the game framebuffer.
void PostFxOGL::FinishImage(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxWorldPlan& plan,
                            GLuint source, GLuint bloom) {
    // The graded image no longer passes white. Finer steps than the game framebuffer's keep it from banding before the
    // last pass dithers it.
    auto ensure = [&](Target& t) {
        EnsureTarget(t, mWidth, mHeight, { GL_RGB10_A2 }, false);
        return t.complete;
    };
    bool fxaa = plan.fxaa && Ready(mFxaaProgram) && ensure(mGraded);
    bool sharpen = plan.sharpen && Ready(mSharpenProgram) && ensure(fxaa ? mAntiAliased : mGraded);
    RunFinal(target, fxaa || sharpen ? mGraded.fbo : target.fbo, frame, plan, source, bloom);
    if (fxaa) {
        RunFxaa(target, frame, mGraded.Color().id, sharpen ? mAntiAliased.fbo : target.fbo);
    }
    if (sharpen) {
        RunSharpen(target, frame, (fxaa ? mAntiAliased : mGraded).Color().id, target.fbo);
    }
}

// The world stage's targets, false if one of them could not be made
bool PostFxOGL::EnsureWorldTargets(const FramebufferOGL& target, const PostFxWorldPlan& plan) {
    bool complete = true;
    auto ensure = [&](Target& t, int width, int height, std::initializer_list<GLenum> formats, bool withDepth) {
        EnsureTarget(t, width, height, formats, withDepth);
        complete = complete && t.complete;
    };
    // Rounded up, so the last row and column of an odd size have a half resolution pixel too
    const int halfWidth = (mWidth + 1) / 2, halfHeight = (mHeight + 1) / 2;
    ensure(mWorldScene, mWidth, mHeight, { target.color_format }, true);
    if (plan.fogPass) {
        ensure(mFog, halfWidth, halfHeight, { GL_RGBA16F }, false);
    }
    if (plan.fallMist) {
        ensure(mFallMist, halfWidth, halfHeight, { GL_RGBA16F }, false);
    }
    if (plan.mistMap) {
        ensure(mMistMap, kMistMapSize, kMistMapSize, { GL_RG16F }, false);
    }
    if (plan.worldPass || plan.depthOfField || plan.dust || plan.embers) {
        ensure(mPingA, mWidth, mHeight, { GL_RGBA16F }, false);
    }
    if ((plan.worldPass || plan.dust || plan.embers) && plan.depthOfField) {
        ensure(mPingB, mWidth, mHeight, { GL_RGBA16F }, false);
    }
    if (plan.bloom) {
        int bw = mWidth, bh = mHeight;
        for (Target& t : mBloomChain) {
            bw = std::max(bw / 2, 1);
            bh = std::max(bh / 2, 1);
            ensure(t, bw, bh, { GL_RGBA16F }, false);
        }
    }
    return complete;
}

void PostFxOGL::RunWorldStage(const FramebufferOGL& target, const PostFxFrame& frame, const PostFxWorldPlan& plan) {
    bool ready = Ready(mFinalProgram) && (!plan.fogPass || Ready(mFogProgram)) &&
                 (plan.specks <= 0.0f || Ready(mSpecksProgram)) && (!plan.fallMist || Ready(mFallMistProgram)) &&
                 (!plan.mistMap || Ready(mMistMapProgram)) && (!plan.worldPass || Ready(mWorldProgram)) &&
                 (!plan.depthOfField || Ready(mDofProgram)) &&
                 (!plan.bloom || (Ready(mBloomPrefilterProgram) && Ready(mBloomDownProgram) && Ready(mBloomUpProgram)));
    if (!ready || !EnsureWorldTargets(target, plan)) {
        return;
    }
    CaptureScene(target, mWorldScene, true, plan.needsDepth);
    MergeFrontDepth(frame);

    GLuint image = mWorldScene.Color().id;
    GLuint fog = 0;
    if (plan.fogPass) {
        if (plan.mistMap) {
            RunMistMap(frame);
        }
        RunFog(frame, plan);
        fog = SmoothFog(frame);
    }
    if (plan.fallMist) {
        DrawFallMist(frame, MistyImpacts(frame), fog);
    }
    if (plan.worldPass) {
        image = RunWorldPass(frame, plan, image, fog, mPingA);
        if (plan.specks > 0.0f) {
            DrawSpecks(frame, plan.specks, mPingA);
        }
    }
    if (plan.taa) {
        image = RunTaa(frame, image);
    }
    if (plan.snow > 0.0f && Ready(mSnowProgram) && Ready(mCopyProgram)) {
        image = DrawSnow(frame, plan.snow, image, fog);
    }
    if (plan.dust && Ready(mDustProgram) && Ready(mCopyProgram)) {
        image = DrawDust(frame, image, fog);
    }
    if (plan.embers && Ready(mLavaEmbersProgram) && Ready(mCopyProgram)) {
        image = DrawEmbers(frame, image, fog);
    }
    if (plan.depthOfField) {
        image = RunDof(frame, image, image == mPingA.Color().id ? mPingB : mPingA);
    }
    GLuint bloom = plan.bloom ? RunBloom(image, plan.bloomThreshold) : 0;
    FinishImage(target, frame, plan, image, bloom);
}

// Saves the GL state a stage changes, which EndStage puts back
PostFxOGL::SavedState PostFxOGL::BeginStage(const PostFxFrame& frame) {
    SavedState saved = SaveState();
    mDevTools->BeginStage(frame.stage);
    mDevTools->ReloadChangedShaders(*this);
    EnsureQuad();
    SetPassState();
    return saved;
}

void PostFxOGL::EndStage(const FramebufferOGL& target, const PostFxFrame& frame, const SavedState& saved) {
    mDevTools->EndStage(*this, target, frame);
    RestoreState(saved);
}

// A stage with nothing to draw doesn't touch GL at all
void PostFxOGL::Apply(const FramebufferOGL& target, const PostFxFrame& frame) {
    if (frame.params == nullptr) {
        return;
    }
    mWidth = (int)target.width;
    mHeight = (int)target.height;

    if (frame.stage == POSTFX_STAGE_OPAQUE_END) {
        mFrame++;
        mTime = Seconds();
        RememberView(frame);
        ResetShadowInputs();
        // While the map targets linger after material maps leave the screen, they hold nothing worth shading
        mMapsValid = mGBufferValid && mGBufferMaps && frame.materialMaps;
        mSurfaceNormalsValid = mGBufferValid && frame.surfaceNormals;
        mMotionValid = mGBufferValid && mGBufferMotion;
        mKeptValid = mWetValid = mCausticsHanded = false;
        mOpaqueImage = 0;
        mFloatLight = false;
        AdvanceClouds(frame);
        AdvanceWaves(frame);
        SelectWindows(frame);
        SelectFootprints(frame);
        UpdateTerrainMap(*frame.params);
        UpdateLavaMap(frame);
        PostFxOpaquePlan plan =
            PlanOpaqueStage(frame, mMapsValid, mWindows.count > 0, !mFootprints.empty(), mLavaShown);
        if (plan.Any()) {
            SavedState saved = BeginStage(frame);
            RunOpaqueStage(target, frame, plan);
            EndStage(target, frame, saved);
        }
    } else if (frame.stage == POSTFX_STAGE_WORLD_END) {
        mFlamesHeatAir = FlamesHeatAir(frame);
        // Light brighter than white is only shown by the final pass, so a frame with float light always runs it
        PostFxWorldPlan plan = PlanWorldStage(frame, mShadowsValid, mWindowMapsValid, mMapsValid, mWetValid,
                                              mFloatLight, mLavaAirShown, mFlamesHeatAir);
        if (plan.run) {
            SavedState saved = BeginStage(frame);
            RunWorldStage(target, frame, plan);
            EndStage(target, frame, saved);
        }
        // Only what reads the air steps it: plants (ice crystals never move), the ground cover and falling snow
        StepAir(frame, PlantsMayGrow(frame) || plan.cover > 0.0f || plan.snow > 0.0f);
        mGBufferValid = mMapsValid = mSurfaceNormalsValid = mMotionValid = false;
        mKeptValid = mWetValid = mCausticsHanded = false;
        mFloatLight = false;
    }
}

} // namespace Fast
#endif
