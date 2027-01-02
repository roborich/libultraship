#pragma once

#include <stddef.h>
#include <stdint.h>

#include <algorithm>
#include <array>
#include <cmath>

#include "fast/postfx.h"

namespace Fast {

// One level of a texture's mip chain
struct TextureMipLevel {
    const uint8_t* rgba;
    uint32_t width, height;
};

// What a normal map's heights hold. They are uploaded spread over the full depth.
struct NormalMapHeights {
    float range = 0.0f;   // How deep they reach, of LabPBR's full depth: 0 for a flat map
    float gapLine = 0.0f; // Height its lowest texels lie under, where rain gathers first: 0 (none) to 1 of the range
};

// What a rendering backend can do of the post-fx pipeline
struct PostFxCaps {
    bool effects = false;    // The post-fx stages themselves
    bool gbuffer = false;    // The G-buffer that lit models' normals and texture packs' LabPBR maps are drawn into
    bool floatColor = false; // A float game framebuffer, for light brighter than white
};

struct PostFxBounds {
    float min[3];
    float max[3];
};

// A run of solid shadow caster triangles drawn together, small enough to cull as one
struct PostFxCasterChunk {
    size_t firstVert;
    size_t vertCount;
    PostFxBounds bounds;
};

// A run of alpha-tested shadow caster triangles sharing one texture. Batches of one texture follow each other.
struct PostFxCutoutBatch {
    uint32_t textureId;
    bool billboard; // Drawn with a camera-facing matrix
    size_t firstVert;
    size_t vertCount;
    PostFxBounds bounds;
};

// x, y, z, u, v, then the emulated clamp bound for u and v (0 when that axis isn't clamped)
constexpr size_t kPostFxCutoutVertexFloats = 7;

class Texture;

// A growth map's image divided into a grid, and the cells of it that paint a kind anywhere, so that surfaces drawn with
// the rest of the image can be passed over
struct PaintedCells {
    static constexpr int kCells = 32;
    std::array<uint32_t, kCells> rows = {}; // A bit for each column

    // Whether any lies between two texture coordinates, wrapped as the texture wraps
    bool AnyIn(const float from[2], const float to[2], const uint8_t wrap[2]) const;
};

// How a run of ground triangles colors itself: its textures mixed and tinted as the game's combiner does, and the
// growth maps that say where plants grow on them
struct PostFxGroundMaterial {
    uint32_t textures[2];         // 0 for a texture the combiner doesn't read
    float texture1Share;          // How much of texture 1 mixes into texture 0
    bool multiplied;              // Its color is the textures' product instead; the share still mixes their growth
    bool texture0Alpha;           // ...with texture 0's alpha in place of its color
    float texture1Less[3];        // Taken off texture 1's color before it is multiplied in
    float tint[3];                // Constant color the textures are multiplied by
    bool overlay;                 // Drawn over the ground below it, covering it by texture 0's alpha
    uint32_t growth[2];           // Each texture's growth map, 0 for none or not uploaded yet
    const Texture* growthMaps[2]; // The same maps' texels, for plants placed before they draw; null where growth is 0
    const PaintedCells* iceCells[2]; // Where those maps paint ice crystals, null for nowhere
    uint8_t wrap[2][2];              // Each texture's N64 wrap mode (cms, cmt), which its growth map wraps by
    uint8_t placedPlants;            // The placed plants its growth maps grow somewhere (kPostFxWallMoss, ...)
    bool lit;               // Shaded by the game's lights, which turn its shade as they move, rather than baked
    bool onActor;           // An actor's, which may move, rather than a room's. Only ice crystals grow there.
    uint32_t heightMaps[2]; // The textures' normal maps if parallax carves them under ice crystals, 0 for none
    float heightDepths[2];  // How deep each one's heights cut, of LabPBR's full depth

    bool operator==(const PostFxGroundMaterial& o) const {
        return textures[0] == o.textures[0] && textures[1] == o.textures[1] && texture1Share == o.texture1Share &&
               multiplied == o.multiplied && texture0Alpha == o.texture0Alpha && texture1Less[0] == o.texture1Less[0] &&
               texture1Less[1] == o.texture1Less[1] && texture1Less[2] == o.texture1Less[2] && tint[0] == o.tint[0] &&
               tint[1] == o.tint[1] && tint[2] == o.tint[2] && overlay == o.overlay && growth[0] == o.growth[0] &&
               growth[1] == o.growth[1] && wrap[0][0] == o.wrap[0][0] && wrap[0][1] == o.wrap[0][1] &&
               wrap[1][0] == o.wrap[1][0] && wrap[1][1] == o.wrap[1][1] && growthMaps[0] == o.growthMaps[0] &&
               growthMaps[1] == o.growthMaps[1] && placedPlants == o.placedPlants && lit == o.lit &&
               onActor == o.onActor && heightMaps[0] == o.heightMaps[0] && heightMaps[1] == o.heightMaps[1] &&
               heightDepths[0] == o.heightDepths[0] && heightDepths[1] == o.heightDepths[1];
    }
    bool Grows() const {
        return growth[0] != 0 || growth[1] != 0;
    }
};

// The kind codes growth maps give the grass of lawns and of Clock Town, which grows on walls too where they're painted;
// moss; vines climbing walls; and ice crystals
constexpr uint8_t kPostFxLawnKind = 0;
constexpr uint8_t kPostFxTownGrassKind = 1;
constexpr uint8_t kPostFxMossKind = 10;
constexpr uint8_t kPostFxVineKind = 12;
constexpr uint8_t kPostFxIceKind = 15;
// The kinds of the flowers the game names (PostFxParams::flowerTextures), the first of up to kPostFxMaxFlowers
constexpr uint8_t kPostFxFirstFlowerKind = 20;
constexpr int kPostFxMaxFlowers = 4;
// The plants that are placed on the surfaces whose growth maps grow them, as flags: moss, vines and grass on walls,
// flowers on the ground, and ice crystals on both
constexpr uint8_t kPostFxWallMoss = 1;
constexpr uint8_t kPostFxWallVines = 2;
constexpr uint8_t kPostFxWallGrass = 4;
constexpr uint8_t kPostFxFlowers = 8;
constexpr uint8_t kPostFxIceCrystals = 16;
constexpr uint8_t kPostFxWallPlants = kPostFxWallMoss | kPostFxWallVines | kPostFxWallGrass | kPostFxIceCrystals;

// The flowers' images side by side, each width / count texels wide. version changes whenever the image does.
struct PostFxFlowerAtlas {
    const uint8_t* rgba;
    uint32_t width, height;
    int count;
    uint32_t version;
};

// A run of ground triangles sharing a material
struct PostFxGroundBatch {
    PostFxGroundMaterial material;
    size_t firstVert;
    size_t vertCount;
};

// x, y, z, texture 0's u and v, texture 1's u and v, then the game's lit vertex color
constexpr size_t kPostFxGroundVertexFloats = 10;

// A triangle's corner as the interpreter captures it, for the ground and for water. The ground keeps all but the
// shade's alpha.
struct PostFxGroundVertex {
    float world[3];
    float uv[2][2];
    float shade[4];
};

// How a run of the game's water triangles colors itself: its textures through the game's own color combiner, which
// the water shader runs as the game would
struct PostFxWaterMaterial {
    uint32_t textures[2]; // 0 for a texture the combiner doesn't read
    uint64_t combineMode; // The RDP's, as the interpreter keeps it
    bool twoCycle;
    float prim[4];
    float env[4];
    float primLodFrac;
    float waveScale; // Of the water box's waves, smaller on small pools
    bool rapids;     // Drawn with a waterfall's texture

    bool operator==(const PostFxWaterMaterial& o) const {
        return textures[0] == o.textures[0] && textures[1] == o.textures[1] && combineMode == o.combineMode &&
               twoCycle == o.twoCycle && std::equal(prim, prim + 4, o.prim) && std::equal(env, env + 4, o.env) &&
               primLodFrac == o.primLodFrac && waveScale == o.waveScale && rapids == o.rapids;
    }
};

struct PostFxWaterBatch {
    PostFxWaterMaterial material;
    bool aboveEye; // Its triangles lie above the eye, which sees them from the water beneath
    size_t firstVert;
    size_t vertCount;
};

// Uploaded as is, so tightly packed floats
struct PostFxWaterVertex {
    float world[3];
    float uv[2][2];
    float shade[4]; // The shade color the combiner reads, with its alpha
    float lodFrac;  // What the combiner's LOD fraction reads, which the interpreter gives each triangle
};
static_assert(sizeof(PostFxWaterVertex) == 12 * sizeof(float), "PostFxWaterVertex is uploaded as packed floats");

// A run of the game's water triangles, which post-fx draws its own water surface in place of
struct PostFxWaterRun {
    const PostFxWaterVertex* verts;
    size_t vertCount;
    const PostFxWaterBatch* batches;
    size_t batchCount;
};

// A corner of a waterfall's triangle as the game draws it
struct PostFxFallCorner {
    float world[3];
    float texel[2]; // Its place on the texture, before the texture scrolls
    float shown;    // How opaque the game draws it there
};

// Uploaded as is, so tightly packed floats
struct PostFxFallVertex {
    float world[3];
    float along;  // World units the water has fallen by here
    float across; // ...and lies across the fall
    float share;  // ...as a share of the fall's width
    float width;  // World units across the fall
    float toFoot; // World units left to fall
    float out[3]; // The way the sheet faces there
    float shown;  // How opaque the game draws it there
};
static_assert(sizeof(PostFxFallVertex) == 12 * sizeof(float), "PostFxFallVertex is uploaded as packed floats");

enum class PostFxFallKind {
    Sheet,
    Spill, // Water over a low step, whose surface hides the step from what is laid over the opaque world later
    Bell,  // A fountain's falling water, all around its middle
    Jet,   // ...and the water that rises within it
};

struct PostFxFallBatch {
    size_t firstVert;
    size_t vertCount;
    PostFxFallKind kind;
};

struct PostFxFallRun {
    const PostFxFallVertex* verts;
    size_t vertCount;
    const PostFxFallBatch* batches;
    size_t batchCount;
};

// A flame as the game draws it, on a card
struct PostFxFlame {
    float base[3]; // The middle of the card's foot
    float seed;    // Tells its pattern from other flames'
    float up[3];   // The card's whole height
    float alpha;
    float right[3]; // Half its width
    float depth;    // How much of its second sheet shows, which many flames over one another go without
    float core[3];  // The game's colors for its middle and its edges
    float pad1;
    float edge[3];
    float pad2;
    float lean[3]; // How far its tip trails from straight up the card
    float pad3;
};
static_assert(sizeof(PostFxFlame) == 24 * sizeof(float), "PostFxFlame is uploaded as packed floats");

struct PostFxFlameRun {
    const PostFxFlame* flames;
    size_t count;
};

// Where a waterfall lands: a line across the water, or the ground. Or the lip where it runs over the edge of the water
// above, which only whitens that.
struct PostFxFallImpact {
    float line[4]; // x and z of one end, then of the other
    float y;
    float out[2]; // The way it falls outward, x and z of a unit vector; zero where it falls straight down
    float lean;   // World units it moves outward from its lip to where it lands
    float drop;   // World units it falls
    float reach;  // World units around it the water churns
    float round;  // World units from the line's one point to where a fountain lands all around it, else 0
    bool inWater;
    bool lip;
};
// The impacts drawn at most, nearest first
constexpr int kPostFxMaxFallImpacts = 12;

// Everything a post-fx stage needs from the interpreter, in the GL clip conventions the geometry was drawn with.
// Matrices are N64 row-vector order (clip = [x y z 1] * m), so they upload to GLSL as-is for `m * v`.
struct PostFxFrame {
    int stage;
    const PostFxParams* params;
    uint32_t world;          // Counts the worlds drawn, so a backend can tell this world's stages from another's
    float viewProj[4][4];    // World -> clip as rasterized (aspect, y-flip and jitter applied)
    float clipToWorld[4][4]; // Inverse of viewProj
    float eye[3];
    int viewport[4]; // x, y, width, height in framebuffer pixels
    float jitter[2]; // Sub-pixel offset the world was drawn with for TAA, in clip x and y per unit of w
    float fogMul, fogOffset;
    float fogColor[3];
    // The scene's own fog position, kept with the game's fog off: under water the water's color fades in along it
    float sceneFogMul, sceneFogOffset;
    const float* casterTris; // World-space shadow caster triangles, xyz per vertex
    size_t casterVertCount;
    const PostFxCasterChunk* casterChunks;
    size_t casterChunkCount;
    size_t pointCasterChunkCount; // Leading chunks that shadow point lights; camera-facing billboards follow
    const float* cutoutVerts;     // kPostFxCutoutVertexFloats per vertex
    size_t cutoutVertCount;
    const PostFxCutoutBatch* cutoutBatches;
    size_t cutoutBatchCount;
    // The ground the world drew so far, which grass grows from. kPostFxGroundVertexFloats per vertex.
    const float* groundVerts;
    size_t groundVertCount;
    const PostFxGroundBatch* groundBatches;
    size_t groundBatchCount;
    // Surfaces that don't face up whose growth maps grow moss or vines, laid out as the ground is
    const float* wallVerts;
    size_t wallVertCount;
    const PostFxGroundBatch* wallBatches;
    size_t wallBatchCount;
    const PostFxFallImpact* fallImpacts; // Where the scene's waterfalls land, as last drawn
    size_t fallImpactCount;
    PostFxFlameRun flames;            // Those the world has drawn so far
    const PostFxFlowerAtlas* flowers; // Null until the flowers' images load, and where none do
    // params' point lights at this rendered frame's point between game ticks
    int numPointLights;
    PostFxPointLight pointLights[POSTFX_MAX_POINT_LIGHTS];
    // params' searchlight beams, likewise
    int numBeams;
    PostFxBeam beams[POSTFX_MAX_BEAMS];
    bool surfaceNormals; // The G-buffer holds lit models' normals this frame
    bool materialMaps;   // The G-buffer holds LabPBR maps this frame
    bool specularMaps;   // ...including material maps
};

// Which effects need the world's shadow casters captured, shared by the interpreter and the backends
inline bool PostFxWantsRainWetness(const PostFxParams& p) {
    return p.settings.wetSurfaces && p.wetness > 0.0f;
}

// How thickly the shader's snow falls, from 0 for none to 1
inline float PostFxSnowfall(const PostFxParams& p) {
    return p.settings.snowfall ? std::clamp(p.settings.snowAmount * p.snow, 0.0f, 1.0f) : 0.0f;
}

inline bool PostFxWantsFootprints(const PostFxParams& p) {
    return p.settings.footprints && p.settings.footprintDepth > 0.0f && p.numFootprints > 0;
}

// Where the sky is open straight up, which rain and snow fall from
inline bool PostFxWantsRainMap(const PostFxParams& p) {
    return PostFxWantsRainWetness(p) || PostFxSnowfall(p) > 0.0f;
}

inline bool PostFxWantsLightningMap(const PostFxParams& p) {
    return p.settings.lightning && p.lightningFlash > 0.0f;
}

inline bool PostFxWantsSunShadowMap(const PostFxParams& p) {
    return (p.settings.shadows || p.settings.haze) && p.hasSun;
}

// Whether any of the scene's falls are more than fountains, which only raise mist
inline bool PostFxHasWaterfalls(const PostFxFrame& frame) {
    return std::any_of(frame.fallImpacts, frame.fallImpacts + frame.fallImpactCount,
                       [](const PostFxFallImpact& impact) { return impact.round <= 0.0f; });
}

inline bool PostFxWantsFalls(const PostFxParams& p) {
    return p.settings.waterfalls && p.numFallTextures > 0;
}

// How much mist they raise, and how far their spray wets what lies around them: weaker falls do less of both
inline float PostFxFallMist(const PostFxParams& p) {
    return p.settings.fallMist * p.settings.fallStrength;
}
inline float PostFxFallDamp(const PostFxParams& p) {
    return p.settings.fallDamp * p.settings.fallStrength;
}
// ...and churn the water they land in white less far. Rapids run as white below any.
inline float PostFxFallChurn(const PostFxParams& p, bool rapids) {
    return rapids ? p.settings.fallChurn : p.settings.fallChurn * p.settings.fallStrength;
}

// Whether they wet what lies around them
inline bool PostFxWantsFallDamp(const PostFxParams& p) {
    return PostFxWantsFalls(p) && p.settings.wetSurfaces && PostFxFallDamp(p) > 0.0f;
}

inline bool PostFxWantsFlames(const PostFxParams& p) {
    return p.settings.flames && p.flameTexture != nullptr;
}

inline bool PostFxWantsLava(const PostFxParams& p) {
    return p.settings.lava && p.numLavaTris > 0;
}

inline bool PostFxWantsClouds(const PostFxParams& p) {
    return p.settings.clouds && p.sky.cloudCover > 0.0f;
}

inline bool PostFxWantsCloudSea(const PostFxParams& p) {
    return p.settings.clouds && p.sky.cloudSea.on;
}

inline bool PostFxWantsStars(const PostFxParams& p) {
    return p.settings.stars && p.settings.starBrightness > 0.0f && p.sky.starAmount > 0.0f;
}

inline bool PostFxWantsWindowLight(const PostFxParams& p) {
    return p.settings.windowLight && p.numWindows > 0 &&
           (p.settings.windowLightStrength > 0.0f || p.settings.windowShaftStrength > 0.0f);
}

// Dust floats where no sky shows, or only through windows
inline bool PostFxWantsDust(const PostFxParams& p) {
    bool indoors = !p.openSky || p.numWindows > 0;
    return p.settings.dust && p.settings.dustAmount > 0.0f && p.settings.dustBrightness > 0.0f && indoors &&
           !p.underwater.on;
}

// How many times its radius a local light reaches
inline float PostFxPointRange(const PostFxPointLight& light) {
    return std::clamp(light.range, 1.0f, POSTFX_MAX_POINT_RANGE);
}

// World units a local light reaches
inline float PostFxPointReach(const PostFxPointLight& light) {
    return light.radius * PostFxPointRange(light);
}

inline bool PostFxWantsPointShadows(const PostFxSettings& s) {
    return s.pointLights && s.pointShadows;
}

// Lightning can strike at any point of a stormy frame, so its casters are captured throughout
inline bool PostFxWantsCasters(const PostFxParams& p) {
    return PostFxWantsSunShadowMap(p) || PostFxWantsPointShadows(p.settings) || PostFxWantsRainMap(p) ||
           PostFxWantsWindowLight(p) || (p.settings.lightning && p.stormy);
}

// Ambient occlusion and bounce light at strength 0 draw as they do turned off, so they cost nothing either
inline bool PostFxWantsAo(const PostFxSettings& s) {
    return s.ssao && s.aoStrength > 0.0f;
}

inline bool PostFxWantsBounce(const PostFxSettings& s) {
    return s.bounceLight && s.bounceStrength > 0.0f;
}

// Lighting that turns with the surface. N64 models have few faces, so lit ones shade with their own normals, which
// are smooth across them, rather than the flat ones from depth.
inline bool PostFxWantsSurfaceNormals(const PostFxParams& p) {
    const PostFxSettings& s = p.settings;
    return (s.shadows && p.hasSun) || PostFxWantsAo(s) || PostFxWantsBounce(s) || s.pointLights ||
           PostFxWantsWindowLight(p) || (s.lightning && p.stormy);
}

// Moves the image a world -> clip matrix draws by x and y in clip units per unit of w, as TAA's jitter moves the world
inline void PostFxShiftClip(float viewProj[4][4], float x, float y) {
    for (int i = 0; i < 4; i++) {
        viewProj[i][0] += x * viewProj[i][3];
        viewProj[i][1] += y * viewProj[i][3];
    }
}

// The world is drawn a sub-pixel apart each frame, for TAA to gather
inline bool PostFxWantsJitter(const PostFxParams& p) {
    return p.settings.taa;
}

inline bool PostFxWantsMaterialMaps(const PostFxSettings& s) {
    return s.materialMaps && (s.normalMaps || s.specularMaps);
}

// Squared distance across the ground (x and z) from a point to the nearest point of a box
inline float PostFxDistanceSqXZ(float minX, float minZ, float maxX, float maxZ, const float p[3]) {
    float dx = std::max({ minX - p[0], 0.0f, p[0] - maxX });
    float dz = std::max({ minZ - p[2], 0.0f, p[2] - maxZ });
    return dx * dx + dz * dz;
}

// Grass grows at Grass Density, and under the game's water at a density of its own
inline bool PostFxGrowsGrass(const PostFxSettings& s) {
    return s.grass && std::max(s.grassDensity, s.grassUnderWater) > 0.0f && s.grassHeight > 0.0f;
}

// ...and on land, where grass on walls and flowers grow with it
inline bool PostFxGrowsLandGrass(const PostFxSettings& s) {
    return PostFxGrowsGrass(s) && s.grassDensity > 0.0f;
}

// Ice crystals grow on any surface
inline bool PostFxWantsIceCrystals(const PostFxSettings& s) {
    return s.iceCrystals && s.iceCoverage > 0.0f && s.iceOpacity > 0.0f && s.iceSize > 0.0f && s.iceDistance > 0.0f;
}

inline float PostFxIceReach(const PostFxSettings& s) {
    return PostFxWantsIceCrystals(s) ? s.iceDistance : 0.0f;
}

// Grass and moss grow from a map of the ground, and ice crystals on its triangles; moss and vines grow on walls
inline bool PostFxWantsGroundPlants(const PostFxSettings& s) {
    return PostFxGrowsGrass(s) || s.moss || PostFxWantsIceCrystals(s);
}

// Grass on walls grows with the grass on land
inline bool PostFxWantsWallGrass(const PostFxSettings& s) {
    return s.wallGrass && PostFxGrowsLandGrass(s);
}

// Flowers grow with the grass on land, on the ground it captures
inline bool PostFxWantsFlowers(const PostFxSettings& s) {
    return s.flowers && s.flowerSize > 0.0f && PostFxGrowsLandGrass(s);
}

inline bool PostFxWantsWallPlants(const PostFxSettings& s) {
    return s.moss || s.vines || PostFxWantsWallGrass(s) || PostFxWantsIceCrystals(s);
}

// The placed plants (kPostFxWallMoss, ...) the settings grow, so surfaces whose growth maps grow only others are passed
// over
inline uint8_t PostFxPlacedPlantsGrown(const PostFxSettings& s) {
    return (s.moss ? kPostFxWallMoss : 0) | (s.vines ? kPostFxWallVines : 0) |
           (PostFxWantsWallGrass(s) ? kPostFxWallGrass : 0) | (PostFxWantsFlowers(s) ? kPostFxFlowers : 0) |
           (PostFxWantsIceCrystals(s) ? kPostFxIceCrystals : 0);
}

// Those of them that grow on actors
inline uint8_t PostFxActorPlantsGrown(const PostFxSettings& s) {
    return PostFxWantsIceCrystals(s) && s.iceOnActors ? kPostFxIceCrystals : 0;
}

// How far around the camera the ground is mapped for grass and moss: the further reach of those that grow, with a
// margin for the camera to move by before the next frame's plants read the map. 0 with nothing on the ground.
inline float PostFxGroundMapHalfSize(const PostFxSettings& s) {
    if (!PostFxWantsGroundPlants(s)) {
        return 0.0f;
    }
    return std::max({ PostFxGrowsGrass(s) ? s.grassDistance : 0.0f, s.moss ? s.mossDistance : 0.0f, 100.0f }) * 1.15f;
}

// How far around the map's center ground that grows ice crystals is kept, with the same margin. They don't read the
// map, so their reach doesn't make it coarser.
inline float PostFxIceGroundReach(const PostFxSettings& s) {
    return PostFxIceReach(s) * 1.15f;
}

// The map follows the camera in steps of this share of its width, and of these world units of height, so it can be kept
// in between. Half a step fits in the map's margin past the plants.
constexpr int kPostFxGroundMapSteps = 32;
constexpr float kPostFxGroundMapStepY = 64.0f;

inline std::array<float, 3> PostFxGroundMapCenter(const float eye[3], float halfSize) {
    const float step = std::max(2.0f * halfSize / kPostFxGroundMapSteps, 1.0f);
    return { std::round(eye[0] / step) * step, std::round(eye[1] / kPostFxGroundMapStepY) * kPostFxGroundMapStepY,
             std::round(eye[2] / step) * step };
}

// How far around the camera walls are kept for the plants that grow on them, with the same margin. 0 with none.
inline float PostFxWallReach(const PostFxSettings& s) {
    return std::max({ s.moss ? s.mossDistance : 0.0f, s.vines ? s.vineDistance : 0.0f,
                      PostFxWantsWallGrass(s) ? s.grassDistance : 0.0f, PostFxIceReach(s) }) *
           1.15f;
}

// The game's own plants sway in the wind
inline bool PostFxWantsSway(const PostFxSettings& s) {
    return s.plantSway && s.plantSwayWind > 0.0f;
}

// The wind over the ground, and how far it carries a plant's tip at a point, as a share of the plant's height: slow
// gusts along the way it blows and a faster flutter. The backend's air map is built from the same numbers, and every
// shader the wind moves reads it. Gusts: how often they come along the wind, how fast they travel and how far they
// carry. Flutter: how often it comes along x and along z with the wind blowing along kPostFxWindDir (its pattern turns
// with the wind), how fast and how far. Speeds and reaches are at the game's usual wind (PostFxParams::windStrength 1).
constexpr float kPostFxWindDir[3] = { 0.912f, 0.0f, 0.410f };
constexpr float kPostFxWindGust[3] = { 0.012f, 1.3f, 0.6f };
constexpr float kPostFxWindFlutter[4] = { -0.021f, 0.017f, 3.1f, 0.25f };
// World units a second the air moves for each unit a plant bends, the speed the gusts travel at. The air sways back and
// forth with the plants; a steady wind is the fog's own (kFogSteadyWind).
constexpr float kPostFxWindSpeed = kPostFxWindGust[1] / kPostFxWindGust[0];

// The wind as it blows this frame: its way, how hard, and how far its gusts and flutter have come, which go on from
// where they were as it strengthens or slackens, so they never jump
struct PostFxWindState {
    float dir[3] = { kPostFxWindDir[0], kPostFxWindDir[1], kPostFxWindDir[2] }; // Unit vector across the ground
    float flutterDir[2] = { kPostFxWindFlutter[0], kPostFxWindFlutter[1] };     // Turned with it
    float strength = 1.0f;
    float gustPhase = 0.0f; // Radians
    float flutterPhase = 0.0f;
};

// Steps the wind on by dt seconds, blowing the game's way (x and z) as hard as it does
inline void StepPostFxWind(PostFxWindState& w, const float gameDir[2], float strength, float dt) {
    constexpr float kTwoPi = 6.2831853f;
    float len = std::sqrt(gameDir[0] * gameDir[0] + gameDir[1] * gameDir[1]);
    if (len > 1e-3f) {
        w.dir[0] = gameDir[0] / len;
        w.dir[2] = gameDir[1] / len;
    }
    // The flutter's pattern turns from kPostFxWindDir's to the wind's
    float c = w.dir[0] * kPostFxWindDir[0] + w.dir[2] * kPostFxWindDir[2];
    float s = w.dir[2] * kPostFxWindDir[0] - w.dir[0] * kPostFxWindDir[2];
    w.flutterDir[0] = kPostFxWindFlutter[0] * c - kPostFxWindFlutter[1] * s;
    w.flutterDir[1] = kPostFxWindFlutter[0] * s + kPostFxWindFlutter[1] * c;
    w.strength = std::max(strength, 0.0f);
    w.gustPhase = std::fmod(w.gustPhase + dt * kPostFxWindGust[1] * w.strength, kTwoPi);
    w.flutterPhase = std::fmod(w.flutterPhase + dt * kPostFxWindFlutter[2] * w.strength, kTwoPi);
}

inline void PostFxWind(float x, float z, const PostFxWindState& w, float out[3]) {
    const float gust =
        (std::sin((x * w.dir[0] + z * w.dir[2]) * kPostFxWindGust[0] - w.gustPhase) * kPostFxWindGust[2] +
         std::sin(x * w.flutterDir[0] + z * w.flutterDir[1] + w.flutterPhase) * kPostFxWindFlutter[3]) *
        w.strength;
    for (int i = 0; i < 3; i++) {
        out[i] = w.dir[i] * gust;
    }
}

// Whether post-fx draws the water surfaces in place of the game, finding them among the room's triangles
inline bool PostFxWantsWater(const PostFxParams& p) {
    return p.settings.water && p.numWaterPlanes > 0 && p.groundMtx != nullptr;
}

// Whether sunlit ground under that water shows the light its waves focus
inline bool PostFxWantsCaustics(const PostFxParams& p) {
    return PostFxWantsWater(p) && p.settings.waterCaustics > 0.0f && p.hasSun;
}

// Whether the camera is under water and the view through it is drawn: the water's color and specks fill it, sun
// shafts cross it, and its surface overhead is drawn from below. Part of the water, so off with it.
inline bool PostFxWantsUnderwater(const PostFxParams& p) {
    return PostFxWantsWater(p) && p.settings.underwater && p.underwater.on;
}

// Whether a point lies in the water under a water box's surface
inline bool PostFxUnderPlane(const PostFxWaterPlane& p, const float pos[3]) {
    return pos[1] < p.y && pos[0] >= p.minX && pos[0] <= p.maxX && pos[2] >= p.minZ && pos[2] <= p.maxZ;
}

// How big a water box's waves are, from 1 on open water down to a floor on small pools, which have shorter and lower
// waves, so calmer
inline float PostFxWaveScale(const PostFxWaterPlane& p) {
    constexpr float kFullWaveWidth = 1500.0f; // Open water this wide, in world units, takes the full wave height
    constexpr float kMinWaveScale = 0.3f;
    float width = std::sqrt(std::max(p.maxX - p.minX, 0.0f) * std::max(p.maxZ - p.minZ, 0.0f));
    return std::clamp(width / kFullWaveWidth, kMinWaveScale, 1.0f);
}

// Whether any plants or ice crystals may grow, which all need the scene's floors
inline bool PostFxWantsPlants(const PostFxParams& p) {
    return (PostFxWantsGroundPlants(p.settings) || PostFxWantsWallPlants(p.settings)) && p.groundMtx != nullptr &&
           p.numFloorTris > 0;
}

} // namespace Fast
