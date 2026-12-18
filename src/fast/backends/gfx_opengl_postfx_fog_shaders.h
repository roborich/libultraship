#pragma once

// GLSL for the fog pass: mist lying on the land, a thin cover of it on the ground drifting with the wind, haze lit into
// shafts, and the glow of lights, beams and windows in the air

namespace Fast::PostFxShaders {

// The scene's floors from above (PostFxTerrainMap), heights relative to uTerrainBaseY: the map the mist lies on, and
// the floors stacked over each texel, the highest first, with how far each goes on to its edges. For the fog and the
// ground map.
static const char* kTerrainRead = R"(
uniform sampler2D uTerrainMap;
uniform sampler2D uTerrainLayers;
uniform sampler2D uTerrainEdges;
uniform vec4 uTerrainRect;   // World x and z of the map's corner, then 1 / its size along each
uniform float uTerrainBaseY; // The map's heights are relative to this
uniform float uTerrainOn;    // 0 with no floors to map

const float FLOOR_MARGIN = 8.0; // A point this far under a floor still stands on it
const float NO_LAYER = -1e9;    // A layer's height past a texel's last floor
const int TERRAIN_LAYERS = 4;

// The scene's ground from above: x = the highest floor, y = the lowest, z = the highest smoothed
vec3 TerrainAt(vec2 xz) {
    return textureLod(uTerrainMap, (xz - uTerrainRect.xy) * uTerrainRect.zw, 0.0).xyz + uTerrainBaseY;
}

// Texel coordinates of world xz in the layers, with texel centers on whole numbers
vec2 LayerCoord(vec2 xz) {
    return (xz - uTerrainRect.xy) * uTerrainRect.zw * vec2(textureSize(uTerrainLayers, 0)) - 0.5;
}

ivec2 ClampLayerTexel(ivec2 texel) {
    return clamp(texel, ivec2(0), textureSize(uTerrainLayers, 0) - 1);
}

// World heights of floors as the layers hold them, NO_LAYER for the missing ones, which the map marks far below any
// floor (PostFxTerrainMap::kNoLayer)
vec4 WorldLayers(vec4 layers) {
    return mix(layers + uTerrainBaseY, vec4(NO_LAYER), lessThan(layers, vec4(-30000.0)));
}

// The floors over a texel, the highest first, NO_LAYER past the last
vec4 LayersAt(ivec2 texel) {
    return WorldLayers(texelFetch(uTerrainLayers, ClampLayerTexel(texel), 0));
}

// The floor over a texel that a point at height y stands on: the highest one not above it, or -1 for none
int LayerUnder(vec4 layers, float y) {
    for (int i = 0; i < TERRAIN_LAYERS; i++) {
        if (layers[i] > NO_LAYER && layers[i] - FLOOR_MARGIN <= y) {
            return i;
        }
    }
    return -1;
}

// A floor's edges (PostFxTerrainMap::Edge): how far it goes on to a ledge (x) and to a wall (y), as shares of
// EDGE_REACH, and whether it is grass (z)
vec3 LayerEdges(ivec2 texel, int layer) {
    ivec2 t = ClampLayerTexel(texel);
    return texelFetch(uTerrainEdges, ivec2(t.x * TERRAIN_LAYERS + layer, t.y), 0).xyz;
}
)";

// The floors the mist lies on, for the mist map and the fog pass. Needs kCore, kWater and kTerrain.
static const char* kPreludeFloors = R"(
uniform float uMistGroundY;  // Where the mist settles with no map

// The floor a point stands over: the highest one, or the lowest where the point lies beneath it, under a bridge or roof
float FloorUnder(float y, vec2 floors) {
    return y >= floors.x - FLOOR_MARGIN ? floors.x : floors.y;
}

// Mist lies on the water, not on the bed under it: the highest water over xz above the ground and no higher than top
float WaterOver(vec2 xz, float ground, float top) {
    for (int i = 0; i < 16; i++) {
        if (i >= uNumWater) {
            break;
        }
        vec4 r = uWaterRect[i];
        float y = uWaterY[i];
        if (y > ground && y <= top && xz.x >= r.x && xz.x <= r.z && xz.y >= r.y && xz.y <= r.w) {
            ground = y;
        }
    }
    return ground;
}
)";

// What the ground cover lies on and how the air moves it, for the fog pass. Needs kFloors and kAir.
static const char* kPreludeCover = R"(
uniform sampler2D uNoiseTex;
uniform float uCoverCanopy; // How high the grass stands where it grows, which the ground cover lies on
uniform vec2 uFogSteady;    // How far the steady wind has carried the air the cover drifts in along x and z
uniform float uFogSway;     // How many times as far as the air that bends the plants the gusts sway it
uniform float uFogBoiled;   // Seconds its shapes have changed for, at the rate Fog Sway sets

// ValueNoise from lattice values in a texture: the filter does the blend, with its weights eased the same way
float LatticeNoise(vec2 p) {
    const float NOISE_SIZE = 256.0;
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return textureLod(uNoiseTex, (i + f + 0.5) / NOISE_SIZE, 0.0).r;
}

const float NO_FLOOR = -1e9;

// The four texels around a point, in the order its bilinear weights are taken
const ivec2 COVER_CORNERS[4] = ivec2[](ivec2(0, 1), ivec2(1, 1), ivec2(1, 0), ivec2(0, 0));

// The highest floors of the four texels around texel c + 0.5, in COVER_CORNERS' order (textureGather's)
vec4 HighestLayers(ivec2 c) {
#if __VERSION__ < 400 // textureGather with a component, as here, needs GLSL 4.00
    return vec4(LayersAt(c + COVER_CORNERS[0]).x, LayersAt(c + COVER_CORNERS[1]).x, LayersAt(c + COVER_CORNERS[2]).x,
                LayersAt(c + COVER_CORNERS[3]).x);
#else
    return WorldLayers(textureGather(uTerrainLayers, (vec2(c) + 1.0) / vec2(textureSize(uTerrainLayers, 0)), 0));
#endif
}

// What the ground cover lies on under a point (x): the ground, or the top of the grass where grass grows. The grass is
// only drawn so far out, and past it the cover lies as high as on the grass, which hides where it ends. Also how far
// that floor goes on from there to a ledge (y) and to a wall (z), in world units, EDGE_REACH where it is further, where
// water lies over it, or where the point is more than above over it, too high for its edges to matter.
// Each of the four texels around the point offers its floor the point stands over (LayerUnder), if any: none where no
// floor lies, as under a wall, or where its floors are all above the point. Floors stack, as a ledge does between a
// balcony and the pit under both. The highest offered is the one it lies on, blended with those that lie near it, so the
// cover follows slopes smoothly; filtering the map instead would lay it on walls, between a ledge and the ground below it.
vec3 CoverFloor(vec3 p, float above) {
    if (uTerrainOn < 0.5) {
        return vec3(uMistGroundY, EDGE_REACH, EDGE_REACH);
    }
    vec2 g = LayerCoord(p.xz);
    ivec2 c = ivec2(floor(g));
    vec2 f = g - vec2(c);
    // Mostly the point is over every texel's highest floor, and needs no other
    vec4 floors = HighestLayers(c);
    ivec4 under = ivec4(greaterThan(floors, vec4(NO_LAYER))) - 1;
    if (any(lessThan(vec4(p.y + FLOOR_MARGIN), floors))) {
        for (int k = 0; k < 4; k++) {
            vec4 layers = LayersAt(c + COVER_CORNERS[k]);
            under[k] = LayerUnder(layers, p.y);
            floors[k] = under[k] < 0 ? NO_FLOOR : layers[under[k]];
        }
    }
    float top = max(max(floors.x, floors.y), max(floors.z, floors.w));
    vec4 weights = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y)) *
                   (1.0 - smoothstep(TERRAIN_STEP * 0.5, TERRAIN_STEP, top - floors));
    // The top floor's own texel may lie a whole texel away, with no weight of its own
    float total = dot(weights, vec4(1.0));
    vec3 ground = vec3(top, EDGE_REACH, EDGE_REACH);
    if (total > 1e-6) {
        weights /= total;
        ground.x = dot(floors, weights);
    }
    if (total > 1e-6 && p.y - ground.x <= above) {
        ground.yz = vec2(0.0);
        for (int k = 0; k < 4; k++) {
            if (weights[k] > 0.0) {
                vec3 edges = LayerEdges(c + COVER_CORNERS[k], under[k]);
                ground += weights[k] * vec3(uCoverCanopy * edges.z, edges.xy * EDGE_REACH);
            }
        }
    }
    float water = WaterOver(p.xz, ground.x, p.y + FLOOR_MARGIN);
    return water > ground.x ? vec3(water, EDGE_REACH, EDGE_REACH) : ground;
}

// How far the air has carried the ground cover's streaks, which move with a share of it (FOG_SHARE): on with the
// steady wind, and back and forth with the gusts that bend the grass. Link's stirring sweeps them on top of that
// (Air.swept).
vec2 FogCarried(Air air) {
    return (uFogSteady + air.carried * uFogSway) * FOG_SHARE;
}

// The cover's shapes change as it goes, even where no wind carries it on: the slow curls that bend them drift across
// them at this many world units a second
const vec2 FOG_BOIL = vec2(3.0, -5.0);

vec2 FogBoil() {
    return FOG_BOIL * uFogBoiled;
}
)";

// The floors around the camera seen from above, drawn each frame so that marching through the mist takes one lookup
// a step: x = the floor the mist lies on, where a point is over it, y = the lower floor under bridges
// and roofs, both relative to the eye, which keeps them exact in half floats
static const char* kMistMapFs = R"(
uniform vec4 uMistMapRect; // World x and z of its corner, world units a texel, 1 / its size in world units

out vec4 fragColor;

// Water lifts the floors wherever it lies over them
const float ANY_HEIGHT = 1e30;

void main() {
    vec2 xz = uMistMapRect.xy + gl_FragCoord.xy * uMistMapRect.z;
    vec2 floors = vec2(uMistGroundY);
    if (uTerrainOn > 0.5) {
        floors = TerrainAt(xz).zy;
    }
    floors = vec2(WaterOver(xz, floors.x, ANY_HEIGHT), WaterOver(xz, floors.y, ANY_HEIGHT));
    fragColor = vec4(floors - uEye.y, 0.0, 1.0);
}
)";

// World stage, pass 0, at half resolution. rgb = light scattered toward the eye, a = transmittance (how much of the
// scene still shows through).
static const char* kFogFs = R"(
uniform sampler2D uSceneDepth;
uniform sampler2DShadow uShadowMap;
uniform sampler2D uMistMap;
uniform vec4 uMistMapRect;     // World x and z of its corner, world units a texel, 1 / its size in world units
uniform float uMist;           // The Mist Density setting
uniform float uMistHeight;     // How quickly it thins above the ground
uniform float uCover;          // Ground cover: how thick a patch of it is, 0 for none
uniform float uCoverAmount;    // ...the share of the ground its patches cover, 0 to 1
uniform float uCoverHeight;    // ...how high it reaches above the ground at its thickest
uniform float uCoverWisps;     // ...how much fine detail tears it into wisps, 0 to 1
uniform float uLedgeFade;      // ...world units over which it thins out to nothing toward a ledge's edge, 0 for none
uniform float uCornerPooling;  // ...how much more of it gathers at the foot of walls, 0 for none
uniform float uCornerReach;    // ...within this many world units of them
uniform float uHalo;           // Glow around local lights
uniform float uMistHalo;       // ...and how much more of it the mist around them adds
uniform float uHaze;           // How hazy the air is, which the sun lights into shafts: 0 for haze off
uniform float uPointStrength;  // The local lights' strength setting
uniform float uShafts;         // Under water, how brightly the sun shows in shafts through the waves, 0 for none

out vec4 fragColor;

// The haze, the mist and the ground cover are the same air and are lit alike: by the light from all around, as the
// surfaces around them are, dimmed by Darkness as they are; by torches and flames; and by the sun or moon where it
// reaches them, scattered onward more than to the sides
vec3 AirAmbient() {
    return mix(uAmbientColor, uFogColor, 0.5) * DarknessKept();
}

const float AIR_PHASE_SIDE = 0.2;   // Share of the sun's light the air scatters to every side
const float AIR_PHASE_ONWARD = 0.3; // ...and onward, more the nearer the view is to looking into the sun
const float AIR_PHASE_G = 0.5;

vec3 AirSunLight(vec3 dir) {
    bool sun = uHasSun > 0.5 && uLightDir.y > 0.0;
    return sun ? uLightColor * (AIR_PHASE_SIDE + AIR_PHASE_ONWARD * Phase(AIR_PHASE_G, dot(dir, uLightDir))) : vec3(0.0);
}

// Torches and flames light the air around them, fading out at their reach
const float AIR_LOCAL_LIGHT = 0.6;

vec3 AirLocalLight(vec3 p) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uPointCount; i++) {
        vec3 d = p - uPointPos[i];
        float reach = PointReach(i);
        float f = max(1.0 - dot(d, d) / (reach * reach), 0.0);
        total += uPointColor[i] * f * f;
    }
    return total * (AIR_LOCAL_LIGHT * uPointStrength);
}

// The sun reaching a point past trees and buildings: the near cascade where it covers the point, so the shadows of
// trees and posts show as shafts, then the far one. The lookup moves toward the sun by lift texels of each cascade.
float SunShadowTap(vec3 p, float lift, float atlasTexel) {
    const float NEAR_BIAS = 0.0005;
    if (uShadowsValid < 0.5) {
        return 1.0;
    }
    vec3 uvz = ShadowCoord(0, p + uLightDir * uShadowTexel[0] * lift);
    if (CascadeEdge(uvz) > 0.0) {
        return AtlasTap(uShadowMap, 0, uvz.xy, uvz.z - NEAR_BIAS, atlasTexel);
    }
    return FarCascadeTap(uShadowMap, p + uLightDir * uShadowTexel[1] * lift, atlasTexel);
}

// The sun reaching a point in the air past trees, buildings and clouds
float AirSunVisibility(vec3 p, float atlasTexel) {
    return SunShadowTap(p, 0.0, atlasTexel) * CloudShadow(p);
}

// Mist hugging the ground, thinning above it, the same everywhere: a look across it passes through so much of it that
// any shape in it would even out. It fades out toward MIST_RANGE (from the backend, as far as the mist map reaches).
const float MIST_EXTINCTION = 1.0 / 1800.0; // At full density, at the ground
const float MIST_REFERENCE_HEIGHT = 70.0;   // Mist height the density setting is tuned at
const float MIST_TOP = 4.6;                 // Mist heights above the ground where the layer has thinned to 1%

// The mist map (kMistMapFs) where a point lies: x = the floor the mist lies on where the point is over it, y = the lower
// floor under bridges and roofs
vec2 FloorsAt(vec2 xz) {
    return textureLod(uMistMap, (xz - uMistMapRect.xy) * uMistMapRect.w, 0.0).xy + uEye.y;
}

float MistFloor(vec3 p) {
    return FloorUnder(p.y, FloorsAt(p.xz));
}

// Flattening the layer packs the same mist closer to the ground; raising it spreads it out more gently
float MistThickness() {
    float ratio = MIST_REFERENCE_HEIGHT / uMistHeight;
    return ratio > 1.0 ? ratio : sqrt(ratio);
}

// The mist's density this high above the floor
float MistDensityAt(float above) {
    return uMist * MIST_EXTINCTION * MistThickness() * exp(-above / uMistHeight);
}

float MistDensity(vec3 p) {
    return MistDensityAt(max(p.y - MistFloor(p), 0.0));
}

// The stretch of a ray's span in the air (x = start, y = end) under the top of the mist, as high as it lies over the
// ground at the ray's start, middle and end
vec2 MistSpan(vec3 dir, vec2 air) {
    float ground = max(max(MistFloor(uEye + dir * air.x), MistFloor(uEye + dir * mix(air.x, air.y, 0.5))),
                       MistFloor(uEye + dir * air.y));
    float toTop = ground + MIST_TOP * uMistHeight - uEye.y;
    if (abs(dir.y) < 1e-5) {
        return toTop > 0.0 ? air : vec2(0.0);
    }
    float t = toTop / dir.y;
    // Looking down from above the layer the ray enters it at t; looking up from inside it leaves at t
    vec2 span = dir.y < 0.0 ? vec2(max(t, air.x), air.y) : vec2(air.x, min(t, air.y));
    return span.y > span.x ? span : vec2(0.0);
}

// Toward the end of its range the mist thins out instead of stopping at a line
float MistRangeFade(float t) {
    return 1.0 - smoothstep(MIST_RANGE * 0.85, MIST_RANGE, t);
}

// Ground cover: mist lying only a little deep on the ground in patches, streaming along with the wind faster than the
// mist above. It is thickest at the ground and thins to nothing at its top. Where there is less of it, there are fewer
// and smaller patches, not thinner ones. A patch looks as thick from near as from far: a look across distant ground
// passes through more of it, but past the gaps between patches too.
const float COVER_RANGE = 6000.0;
const float COVER_EXTINCTION = 0.03; // At the ground in the thick of a patch, at density 1
const float COVER_POOL_DRIFT = 0.25; // Share of the streaks' motion the pools move with
// Where its patches lie: streaks drawn out along the wind (COVER_STREAK_SIZE world units along and across it) and
// slower, wider pools make a pattern about 0.5 on average. The cover lies where that rises over a level set by the
// amount, fading in over COVER_EDGE either side of it, so its patches have soft edges. The streaks' lattice lies along
// the wind, not the world's axes, and a slower curl bends it, so the patches show no grid. Within a patch, finer grain
// (COVER_GRAIN_SIZE) makes it thicker and thinner. Far off, where a look across the ground would skip over patches,
// the pattern and grain fade to their average and the edges widen by COVER_FAR_EDGE, from COVER_PATCH_FADE.x to .y
// world units away.
const vec2 COVER_STREAK_SIZE = vec2(240.0, 60.0);
const vec2 COVER_GRAIN_SIZE = vec2(110.0, 28.0);
const float COVER_CURL = 180.0; // How far across the wind the curl bends the streaks
const float COVER_POOL_SIZE = 700.0;
const float COVER_EDGE = 0.12;
const float COVER_FAR_EDGE = 0.15;
const vec2 COVER_PATCH_FADE = vec2(2880.0, 5760.0);
// Cold mist settles in hollows and runs off hilltops: per world unit the ground lies under the land around it, the
// pattern rises this much, by at most COVER_POOL_MOST
const float COVER_POOLING = 1.0 / 400.0;
const float COVER_POOL_MOST = 0.1;
// It thins out toward the edge of a ledge (uLedgeFade) instead of stopping at it, and gathers at the foot of walls and
// steps (uCornerPooling): thicker there, CORNER_LIFT of its height taller and over more of the ground, its pattern
// risen by up to CORNER_RISE
const float CORNER_LIFT = 0.5;
const float CORNER_RISE = 0.15;
// A patch stands this tall at its edge and in its thick, relative to the height setting, and its top rolls up and down
// by COVER_LUMPS of it with its grain
const vec2 COVER_PATCH_HEIGHT = vec2(0.3, 1.2);
const float COVER_LUMPS = 0.35;
// Wisps: finer detail that tears the patches into strands drawn out along the wind and bent with the streaks,
// COVER_WISP_SIZE world units along and across it, fading out with distance from COVER_WISP_FADE.x to .y, where they
// would only shimmer
const vec2 COVER_WISP_SIZE = vec2(80.0, 18.0);
const vec2 COVER_WISP_FADE = vec2(800.0, 2000.0);
// Where Link has stirred it all the way up, the cover is kicked up this many times taller and thinned out this many
// times, mostly into the clear air above it, so that he leaves a clearing in it that fills back in. It thins with the
// churn squared, so the faint churn at the clearing's edge and at the end of his wake hardly shows: the clearing keeps
// to where he walks and fills back in soon after. What is left of it there is torn into wisps.
const float COVER_CHURN_LIFT = 1.0;
const float COVER_CHURN_THIN = 12.0;
// Points along the ray where its height over the ground is found, crowded toward its end, where it meets the ground,
// and the pieces the part of it under the cover's top is cut into, each with the cover's shape where it lies
const int COVER_POINTS = 5;
const float COVER_ALONG[COVER_POINTS] = float[](0.0, 0.6, 0.87, 0.97, 1.0);
const int COVER_PIECES = 4;
// A thin layer seen edge-on is far thicker than seen from above, and would lie as a white sheet over all distant
// ground. Like a small cloud, a patch instead looks no thicker than it does from this steep a look (the sine of the
// angle between the ray and the ground), however shallow the look across it.
const float COVER_SHALLOWEST = 0.35;

// The cover's slow patterns where it lies: x = the curl that bends its streaks, y = its pools, both about -0.5 to 0.5
// flow: FogCarried, swept: Air.swept
vec2 CoverSwirl(vec2 xz, vec2 flow, vec2 swept) {
    return vec2(LatticeNoise((xz - flow - swept - FogBoil()) / 350.0 + 5.3),
                LatticeNoise((xz - flow * COVER_POOL_DRIFT - swept) / COVER_POOL_SIZE + 9.1)) -
           0.5;
}

// How much lower ground at p lies than the land around it, as a rise in the cover's pattern. The land around is the
// highest floors', so ground under a higher floor, as under a balcony, has none.
float CoverPooling(vec3 p) {
    if (uTerrainOn < 0.5) {
        return 0.0;
    }
    vec3 t = TerrainAt(p.xz);
    if (p.y < t.x - TERRAIN_STEP) {
        return 0.0;
    }
    return clamp((t.z - t.x) * COVER_POOLING, -COVER_POOL_MOST, COVER_POOL_MOST);
}

// How the edges of the floor under the cover shape it, from how far that floor goes on to a ledge (x) and to a wall
// (y): x = its density's scale, y = its height's, z = the rise in its pattern
vec3 CoverAtEdges(vec2 dist) {
    float fade = uLedgeFade > 0.0 ? smoothstep(0.0, uLedgeFade, dist.x) : 1.0;
    float near = uCornerReach > 0.0 ? 1.0 - smoothstep(0.0, uCornerReach, dist.y) : 0.0;
    float pool = uCornerPooling * near;
    return vec3(fade * (1.0 + pool), 1.0 + CORNER_LIFT * pool, CORNER_RISE * pool);
}

// The pattern's level the cover lies over: about half the ground at amount 0.5, none at 0, nearly all at 1
float CoverLevel() {
    return 0.5 + (0.5 - uCoverAmount) * 0.9;
}

// x = density, 0 to about 1, y = height, relative to the setting. dist: how far from the eye xz lies; pooling: the
// ground's (CoverPooling).
vec2 CoverShapeAt(vec2 xz, float dist, float pooling) {
    Air air = AirAt(xz);
    vec2 flow = FogCarried(air);
    vec2 swirl = CoverSwirl(xz, flow, air.swept);
    float pools = swirl.y + 0.5;
    vec2 q = xz - flow - air.swept;
    // Along and across the wind, bent by the curl
    vec2 wind = vec2(dot(q, uWindDir.xz), dot(q, vec2(-uWindDir.z, uWindDir.x))) + vec2(0.0, swirl.x * COVER_CURL);
    float streaks = LatticeNoise(wind / COVER_STREAK_SIZE);
    float far = smoothstep(COVER_PATCH_FADE.x, COVER_PATCH_FADE.y, dist);
    float pattern = mix(streaks * 0.55 + pools * 0.45, 0.5, far) + pooling;
    float level = CoverLevel();
    float edge = COVER_EDGE + COVER_FAR_EDGE * far;
    float thick = smoothstep(level - edge, level + edge, pattern);
    if (thick <= 0.0) {
        return vec2(0.0, 1.0);
    }
    float grain = far < 1.0 ? mix(LatticeNoise(wind / COVER_GRAIN_SIZE + vec2(13.1, 4.7)), 0.5, far) : 0.5;
    float height = mix(COVER_PATCH_HEIGHT.x, COVER_PATCH_HEIGHT.y, thick) * (1.0 + (grain - 0.5) * 2.0 * COVER_LUMPS);
    float density = thick * mix(0.35, 1.65, grain);
    float wisps = uCoverWisps * (1.0 - smoothstep(COVER_WISP_FADE.x, COVER_WISP_FADE.y, dist));
    float churn = min(air.churn * 2.0, 1.0);
    float tear = max(wisps, churn);
    if (tear > 0.0) {
        float strands = LatticeNoise(wind / COVER_WISP_SIZE + vec2(17.3, 3.9));
        density *= mix(1.0, smoothstep(0.25, 0.75, strands) * 2.0, tear);
    }
    density /= 1.0 + COVER_CHURN_THIN * air.churn * air.churn;
    return vec2(density, height * (1.0 + COVER_CHURN_LIFT * air.churn));
}

// Along a stretch of length len whose height over the ground goes evenly from r0 to r1, the integral of the cover's
// profile, which falls as (1 - r / top)^2 from 1 at the ground to 0 at its top
float CoverIntegral(float r0, float r1, float len, float top) {
    float a0 = max(1.0 - r0 / top, 0.0);
    float a1 = max(1.0 - r1 / top, 0.0);
    if (abs(r1 - r0) < 1e-3 * top) {
        return len * a0 * a0;
    }
    return top * len / (3.0 * (r1 - r0)) * (a0 * a0 * a0 - a1 * a1 * a1);
}

// The sun reaching the cover. A low sun spreads the ground's own shadow over many units of the shadow map's depth, so
// the lookup moves toward the sun by a couple of texels' worth of it.
float CoverShadow(vec3 p, float atlasTexel) {
    return SunShadowTap(p, 2.0 / max(uLightDir.y, 0.08), atlasTexel);
}

// The ground under the points along the ray (COVER_ALONG), between which it changes evenly: x = how high the ray is
// over it, y and z = how far its floor goes on to a ledge and a wall (CoverFloor)
struct CoverRay {
    float t[COVER_POINTS];
    vec3 ground[COVER_POINTS];
};

vec3 CoverGroundAt(CoverRay r, float t) {
    for (int i = 1; i < COVER_POINTS; i++) {
        if (t <= r.t[i] || i == COVER_POINTS - 1) {
            return mix(r.ground[i - 1], r.ground[i],
                       clamp((t - r.t[i - 1]) / max(r.t[i] - r.t[i - 1], 1e-3), 0.0, 1.0));
        }
    }
    return r.ground[COVER_POINTS - 1];
}

// The part of the ray under the cover's top: from where it first comes down under it to where it last is under it
vec2 CoverUnder(CoverRay r, float tallest) {
    vec2 under = vec2(-1.0);
    for (int i = 1; i < COVER_POINTS; i++) {
        float r0 = r.ground[i - 1].x, r1 = r.ground[i].x;
        if (min(r0, r1) >= tallest || r.t[i] <= r.t[i - 1]) {
            continue;
        }
        float enter = r0 > tallest ? mix(r.t[i - 1], r.t[i], (r0 - tallest) / (r0 - r1)) : r.t[i - 1];
        float leave = r1 > tallest ? mix(r.t[i - 1], r.t[i], (r0 - tallest) / (r0 - r1)) : r.t[i];
        under = vec2(under.x < 0.0 ? enter : under.x, leave);
    }
    return under;
}

// The cover lies thin enough that the light reaching it changes little along the stretches a ray crosses it in, so it is
// lit once, where most of what the ray meets of it lies
vec4 GroundCover(vec3 dir, vec2 air, float noise, float atlasTexel) {
    float start = air.x;
    float end = min(air.y, COVER_RANGE);
    if (end <= start) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }
    float tallest = uCoverHeight * COVER_PATCH_HEIGHT.y * (1.0 + COVER_LUMPS) * (1.0 + COVER_CHURN_LIFT) *
                    (1.0 + CORNER_LIFT * uCornerPooling);
    CoverRay ray;
    for (int i = 0; i < COVER_POINTS; i++) {
        ray.t[i] = mix(start, end, COVER_ALONG[i]);
        vec3 p = uEye + dir * ray.t[i];
        vec3 ground = CoverFloor(p, tallest);
        ray.ground[i] = vec3(max(p.y - ground.x, 0.0), ground.yz);
    }
    vec2 under = CoverUnder(ray, tallest);
    if (under.y <= under.x) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }
    // The pieces lie near where the ray meets the ground, which says how much the cover pools there for all of them
    float pooling = CoverPooling(uEye + dir * end);
    float depth = 0.0;
    vec3 center = vec3(0.0);
    vec2 crossed = vec2(0.0); // How far the ray rose or fell over the ground under the cover's top, and how far it went
    float len = (under.y - under.x) / float(COVER_PIECES);
    for (int k = 0; k < COVER_PIECES; k++) {
        float t0 = under.x + len * float(k);
        vec3 g0 = CoverGroundAt(ray, t0);
        vec3 g1 = CoverGroundAt(ray, t0 + len);
        float r0 = g0.x, r1 = g1.x;
        crossed += vec2(abs(r1 - r0), len);
        if (min(r0, r1) >= tallest) {
            continue;
        }
        float at = t0 + len * noise;
        vec3 s = uEye + dir * at;
        vec3 edges = CoverAtEdges(mix(g0.yz, g1.yz, noise));
        vec2 shape = CoverShapeAt(s.xz, at, pooling + edges.z) * edges.xy;
        if (shape.x <= 0.0) {
            continue;
        }
        float top = uCoverHeight * shape.y;
        float piece = uCover * COVER_EXTINCTION * shape.x * CoverIntegral(r0, r1, len, top);
        // Lit halfway up the layer
        s.y += top * 0.5 - mix(r0, r1, noise);
        center += s * piece;
        depth += piece;
    }
    if (depth < 1e-5) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }
    center /= depth;
    depth *= min(max(crossed.x / crossed.y, 0.03) / COVER_SHALLOWEST, 1.0);
    vec3 light = AirAmbient() + AirLocalLight(center);
    vec3 sunLight = AirSunLight(dir);
    if (Peak(sunLight) > 0.0) {
        light += sunLight * CoverShadow(center, atlasTexel) * CloudShadow(center);
    }
    float trans = exp(-depth);
    return vec4(light * (1.0 - trans), trans);
}

// The air glows around each light, and more where mist hangs around it
vec3 MistHalos(vec3 dir, float sceneDist) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uPointCount; i++) {
        float glow = HaloGlow(i, dir, sceneDist);
        if (glow <= 0.0) {
            continue;
        }
        float mist = 0.0;
        if (uMist > 0.0 && uMistHalo > 0.0) {
            mist = MistDensity(uPointPos[i]) / (MIST_EXTINCTION * MistThickness());
        }
        total += uPointColor[i] * glow * (uHalo + uMistHalo * mist);
    }
    return total;
}

// Haze: the same amount of it fills all of the air, thinning slowly with height above the ground, high enough to fill
// the air under trees. Where the sun lights it past trees and buildings, it shows in shafts.
const float HAZE_HEIGHT = 700.0;           // Height over which it thins by e
const float HAZE_EXTINCTION = 1.0 / 3500.0; // At full haze, at the ground
const float HAZE_RANGE = 10000.0;           // How far along a ray it is marched
const float SHAFT_RANGE = 4000.0;           // Past here the shadows that make shafts are coarse

// The air's density at a point t along the ray: x = the mist's, y = the haze's
vec2 AirDensity(vec3 p, float t) {
    float above = max(p.y - MistFloor(p), 0.0);
    float mist = MistDensityAt(above) * MistRangeFade(t);
    float haze = uHaze * HAZE_EXTINCTION * exp(-above / HAZE_HEIGHT);
    return vec2(mist, haze);
}

// Marches one stretch of a ray (x = start, y = end) in steps, crowded toward its start if crowded (where shafts are
// sharpest, nearest the eye), and adds what it scatters toward the eye behind what is already in front (acc: rgb =
// light, a = transmittance)
vec4 MarchStretch(vec4 acc, vec3 dir, vec2 stretch, int steps, bool crowded, float noise, vec3 ambient, vec3 sunLight,
                  float atlasTexel) {
    if (stretch.y <= stretch.x) {
        return acc;
    }
    bool sun = Peak(sunLight) > 0.0;
    float crowd = crowded ? 2.0 : 1.0;
    float prev = stretch.x;
    for (int i = 0; i < steps; i++) {
        float next = mix(stretch.x, stretch.y, pow(float(i + 1) / float(steps), crowd));
        float t = mix(prev, next, noise);
        vec3 p = uEye + dir * t;
        vec2 parts = AirDensity(p, t);
        float density = parts.x + parts.y;
        if (density > 1e-8) {
            vec3 light = ambient + AirLocalLight(p);
            if (sun) {
                light += sunLight * AirSunVisibility(p, atlasTexel);
            }
            float absorbed = 1.0 - exp(-density * (next - prev));
            acc.rgb += acc.a * absorbed * light;
            acc.a *= 1.0 - absorbed;
        }
        prev = next;
    }
    return acc;
}

// The haze and the mist along a ray's span in the air (x = start, y = end). The mist lies in a layer over the ground,
// so the ray is marched in up to three stretches: through the haze before the layer, through the layer, and through
// the haze past it, each with its own steps, so the layer gets most of them wherever it lies along the ray. Without a
// layer the first stretch ends where the shafts do.
const int LAYER_STEPS = 14;
const int HAZE_STEPS = 12;
const int FAR_HAZE_STEPS = 8;

vec4 MarchAir(vec3 dir, vec2 air, float noise, float atlasTexel) {
    bool haze = uHaze > 0.0;
    float end = min(air.y, haze ? HAZE_RANGE : MIST_RANGE);
    vec2 layer = uMist > 0.0 ? MistSpan(dir, vec2(air.x, min(air.y, MIST_RANGE))) : vec2(0.0);
    if (layer.y <= layer.x) {
        layer = vec2(min(end, SHAFT_RANGE));
    }
    vec2 nearHaze = haze ? vec2(air.x, layer.x) : vec2(0.0);
    vec2 farHaze = haze ? vec2(layer.y, end) : vec2(0.0);
    bool layerCrowded = layer.x <= air.x;
    vec3 ambient = AirAmbient();
    vec3 sunLight = AirSunLight(dir);
    vec4 acc = vec4(0.0, 0.0, 0.0, 1.0);
    acc = MarchStretch(acc, dir, nearHaze, HAZE_STEPS, true, noise, ambient, sunLight, atlasTexel);
    acc = MarchStretch(acc, dir, layer, LAYER_STEPS, layerCrowded, noise, ambient, sunLight, atlasTexel);
    return MarchStretch(acc, dir, farHaze, FAR_HAZE_STEPS, true, noise, ambient, sunLight, atlasTexel);
}

// Sun light under water: it comes down steeper than above, bent by the surface, and the waves gather it into shafts that
// sway as they move. Each point in the water gets the light that entered the surface above it toward the sun, dimmed by
// the water on its way down and on its way to the eye.
const int SHAFT_STEPS = 16;
const float SHAFT_REACH = 1200.0;   // How far along a ray the shafts are marched
const float SHAFT_SCATTER = 3.0;    // Of how quickly the water hides things, how much of the sun's light it scatters
const float SHAFT_ONWARD = 0.25;    // Water scatters light mostly onward
const float SHAFT_WIDTH = 0.6;      // Of the longest wave, how wide the shafts run
const float SHAFT_GAPS = 0.45;      // Of the waves' gathering, how much leaves dark water between the shafts

// The way sun light runs under water, up toward where it came in
vec3 SunUnderWater() {
    return -refract(-uLightDir, vec3(0.0, 1.0, 0.0), 1.0 / 1.33);
}

// How much of the sun's light the waves gather where it came through the surface at xz: broad, slowly swaying shafts
float ShaftPattern(vec2 xz, float k) {
    vec2 p = xz * k * SHAFT_WIDTH;
    float drift = uWaveTime * 0.15;
    float n = ValueNoise(p + vec2(drift, -0.6 * drift)) * 0.65 + ValueNoise(p * 2.3 + vec2(-drift, 0.8 * drift)) * 0.35;
    float shaft = smoothstep(SHAFT_GAPS, 0.85, n);
    return shaft * shaft * 3.0;
}

vec4 WaterShafts(vec3 dir, float dist, int plane, float noise, float atlasTexel) {
    vec3 l = SunUnderWater();
    if (uHasSun < 0.5 || uLightDir.y <= 0.0 || l.y <= 0.0) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }
    vec3 sigma = WaterExtinction();
    float clearest = min(sigma.r, min(sigma.g, sigma.b));
    float end = min(dist, SHAFT_REACH);
    float k = uWaterWaves[plane].y;
    vec3 light = uLightColor * ShaftPhase(dir, l, SHAFT_ONWARD) * clearest * SHAFT_SCATTER * uShafts;
    vec3 total = vec3(0.0);
    float prev = 0.0;
    for (int i = 0; i < SHAFT_STEPS; i++) {
        // Crowded toward the eye, where the shafts are sharpest
        float next = end * pow(float(i + 1) / float(SHAFT_STEPS), 2.0);
        float t = mix(prev, next, noise);
        vec3 p = uEye + dir * t;
        float depth = max(uWaterY[plane] - p.y, 0.0);
        vec2 entry = p.xz + l.xz * (depth / l.y);
        float shaft = ShaftPattern(entry, k) * SunShadowTap(p, 0.0, atlasTexel);
        total += exp(-sigma * (depth / l.y + t)) * shaft * (next - prev);
        prev = next;
    }
    return vec4(light * total, 1.0);
}

// a in front of b along the ray
vec4 InFront(vec4 a, vec4 b) {
    return vec4(b.rgb * a.a + a.rgb, a.a * b.a);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy) * 2;
    fragColor = vec4(0.0, 0.0, 0.0, 1.0);
    if (OutsideViewport(vec2(p) + 0.5)) {
        return;
    }
    float depth = texelFetch(uSceneDepth, clamp(p, ivec2(0), ivec2(uTexSize) - 1), 0).r;
    ViewRay ray = RayThrough(vec2(p) + 0.5, depth);
    float noise = FrameNoise(gl_FragCoord.xy);
    float atlasTexel = 1.0 / float(textureSize(uShadowMap, 0).x);
    // The depth buffer holds the ground beneath the water, but light only scatters in the air above it
    // Under water only the sun's shafts light it: what lies past its surface shows through the surface drawn over it
    int eyeWater = uUnderwater > 0.5 ? EyeWater() : -1;
    if (eyeWater >= 0) {
        if (uShafts > 0.0) {
            fragColor = WaterShafts(ray.dir, min(ray.dist, WaterExit(ray.dir, ray.dist)), eyeWater, noise, atlasTexel);
        }
        return;
    }
    int plane;
    ray.dist = WaterDistance(ray.dir, ray.dist, plane);
    vec2 air = vec2(WaterExit(ray.dir, ray.dist), ray.dist);

    // The cover lies farthest along the ray, on the ground it ends at, with the mist in front of it
    if (uCover > 0.0) {
        fragColor = GroundCover(ray.dir, air, noise, atlasTexel);
    }
    if (uMist > 0.0 || uHaze > 0.0) {
        fragColor = InFront(MarchAir(ray.dir, air, noise, atlasTexel), fragColor);
    }
    if (uPointCount > 0 && (uHalo > 0.0 || uMistHalo > 0.0)) {
        fragColor.rgb += MistHalos(ray.dir, ray.dist);
    }
    if (uBeamCount > 0) {
        fragColor.rgb += Beams(ray.dir, ray.dist);
    }
    if (uWindowCount > 0) {
        fragColor.rgb += WindowShafts(ray.dir, ray.dist, noise);
    }
}
)";

} // namespace Fast::PostFxShaders
