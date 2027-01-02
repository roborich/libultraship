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
        float y = uWaterY[i];
        if (y > ground && y <= top && InWaterRect(i, xz)) {
            ground = y;
        }
    }
    return ground;
}
)";

// Noise cheap enough to read many times a pixel
static const char* kLatticeNoise = R"(
uniform sampler2D uNoiseTex;

// ValueNoise from lattice values in a texture: the filter does the blend, with its weights eased the same way
float LatticeNoise(vec2 p) {
    const float NOISE_SIZE = 256.0;
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return textureLod(uNoiseTex, (i + f + 0.5) / NOISE_SIZE, 0.0).r;
}

// LatticeNoise with height: slices of it, each far from the last on the texture
float LatticeNoise3(vec3 p) {
    const vec2 SLICE = vec2(37.0, 17.0);
    float i = floor(p.y);
    float f = p.y - i;
    f = f * f * (3.0 - 2.0 * f);
    // Wrapped, as the texture is, so that the slices never lie too far along it to tell apart
    vec2 at = p.xz + mod(SLICE * i, 256.0);
    return mix(LatticeNoise(at), LatticeNoise(at + SLICE), f);
}
)";

// What the ground cover lies on and how the air moves it, for the fog pass. Needs kFloors, kAir and
// kLatticeNoise.
static const char* kPreludeCover = R"(
uniform float uCoverCanopy; // How high the grass stands where it grows, which the ground cover lies on
uniform vec2 uFogSteady;    // How far the steady wind has carried the air the cover drifts in along x and z
uniform float uFogSway;     // How many times as far as the air that bends the plants the gusts sway it
uniform float uFogBoiled;   // Seconds its shapes have changed for, at the rate Fog Sway sets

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

// How far the air has carried the ground cover's banks, which move with a share of it (FOG_SHARE): on with the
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
uniform float uCover;          // Ground cover: how thick a bank of it is, 0 for none
uniform float uCoverAmount;    // ...the share of the ground its banks cover, 0 to 1
uniform float uCoverHeight;    // ...how high it reaches above the ground at its thickest
uniform float uCoverWisps;     // ...how much its billows are torn into strands, 0 to 1
uniform float uLedgeFade;      // ...world units over which it thins out to nothing toward a ledge's edge, 0 for none
uniform float uCornerPooling;  // ...how much more of it gathers at the foot of walls, 0 for none
uniform float uCornerReach;    // ...within this many world units of them
uniform float uHalo;           // Glow around local lights
uniform float uMistHalo;       // ...and how much more of it the mist around them adds
uniform float uRoomShafts;     // How strongly the sun shows in the air of a room it shines into, 0 for not at all
uniform float uHaze;           // How hazy the air is, which the sun lights into shafts: 0 for haze off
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

// Torches and flames light the air around them, falling off as their light on surfaces does (Falloff), only faster
const float AIR_LOCAL_LIGHT = 0.6;
const float AIR_LAVA_LIGHT = 0.12;

vec3 AirLocalLight(vec3 p) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uPointCount; i++) {
        vec3 d = p - uPointPos[i];
        float f = max(PointFalloff(i, dot(d, d)), 0.0);
        total += uPointColor[i] * f * f;
    }
    total *= AIR_LOCAL_LIGHT * uPointStrength;
    if (uLavaLight.r > 0.0) {
        total += uLavaLight * (AIR_LAVA_LIGHT * LavaLightAt(p).w);
    }
    return total;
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

// The sun reaching a point in the air of a room it shines into. The far cascade alone is sharp enough for the openings,
// with a bias small enough that no light leaks through thin walls.
float RoomSunTap(vec3 p, float atlasTexel) {
    const float ROOM_BIAS = 0.0003;
    vec3 uvz = ShadowCoord(1, p);
    return CascadeEdge(uvz) > 0.0 ? AtlasTap(uShadowMap, 1, uvz.xy, uvz.z - ROOM_BIAS, atlasTexel) : 1.0;
}

// The sun reaching a point in the air past trees, buildings and clouds
float AirSunVisibility(vec3 p, float atlasTexel) {
    float lit = uRoomShafts > 0.0 ? RoomSunTap(p, atlasTexel) : SunShadowTap(p, 0.0, atlasTexel);
    return lit > 0.0 ? lit * CloudShadow(p) : 0.0;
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

// Ground cover: a low layer of fog rolling over the ground with the wind, like dry ice, marched as a volume so that its
// lumps, folds and strands have height. Banks of it cover a share of the ground (uCoverAmount), however thick they are
// (uCover). A bank looks as thick from near as from far: a look across distant ground passes through more of it, but
// past the gaps between banks too.
const float COVER_RANGE = 6000.0;
const float COVER_EXTINCTION = 0.03; // At the ground in the thick of a bank, at density 1
const float COVER_POOL_DRIFT = 0.25; // Share of the bands' motion the pools move with
// Where its banks lie: bands drawn out across the wind (world units across and along it), which roll on with it like
// waves, narrower ones that ruffle them, and slower, wider pools make a pattern about 0.5 on average. The cover lies
// where that rises over a level set by the amount, fading in over COVER_EDGE either side of it. The bands' lattice lies
// along the wind, not the world's axes, and a slower curl bends it, so the banks show no grid. Far off, where a look
// across the ground would skip over banks, the pattern fades to its average and the edges widen by COVER_FAR_EDGE, from
// COVER_BANK_FADE.x to .y world units away.
const vec2 COVER_BAND_SIZE = vec2(360.0, 120.0);
const vec2 COVER_RUFFLE_SIZE = vec2(170.0, 60.0);
const float COVER_POOL_SIZE = 700.0;
const vec3 COVER_MIX = vec3(0.45, 0.2, 0.35); // Of the bands, the ruffles and the pools
const float COVER_SPREAD = 0.0753; // How widely that pattern spreads about 0.5, measured, for CoverLevel
const float COVER_CURL = 130.0;    // How far along the wind the curl bends the bands
const float COVER_EDGE = 0.09;
const float COVER_FAR_EDGE = 0.15;
const vec2 COVER_BANK_FADE = vec2(2880.0, 5760.0);
// Cold mist settles in hollows and runs off hilltops: per world unit the ground lies under the land around it, the
// pattern rises this much, by at most COVER_POOL_MOST
const float COVER_POOLING = 1.0 / 400.0;
const float COVER_POOL_MOST = 0.1;
// It thins out toward the edge of a ledge (uLedgeFade) instead of stopping at it, and gathers at the foot of walls and
// steps (uCornerPooling): thicker there, CORNER_LIFT of its height taller and over more of the ground, its pattern
// risen by up to CORNER_RISE
const float CORNER_LIFT = 0.5;
const float CORNER_RISE = 0.15;
// A bank's top stands this tall at its edge and in its thick, relative to the height setting
const vec2 COVER_BANK_HEIGHT = vec2(0.5, 1.4);
// Billows: lumps this many times as wide as the cover is high, within COVER_BILLOW_RANGE world units, and flatter than
// wide, eat into it from its top down, with strands COVER_STRAND_SIZE of their size eating into those (uCoverWisps).
// They lean on ahead with the wind as they rise and tumble over the banks, COVER_ROLL world units a second.
const float COVER_BILLOW_SIZE = 2.2;
const vec2 COVER_BILLOW_RANGE = vec2(28.0, 90.0);
const float COVER_BILLOW_FLAT = 0.7;
const float COVER_BILLOW_LONG = 1.5; // Times as long across the wind as along it
const float COVER_STRAND_SIZE = 0.37;
const float COVER_LEAN = 0.7;
const vec2 COVER_ROLL = vec2(14.0, 6.0); // Along the wind, and up
// How much of the cover the billows eat away, at the ground and at its top
const vec2 COVER_EATEN = vec2(0.35, 1.05);
// How much of the light reaches the folds between billows and the bottom of the layer, and its crests, which also catch
// what the rest scatters
const vec2 COVER_LIGHT = vec2(0.55, 1.3);
// It thins out this near the eye, so that a camera down in it still sees past it
const vec2 COVER_NEAR = vec2(20.0, 160.0);
// Where Link has stirred it all the way up, the cover is kicked up this many times taller and thinned out this many
// times, mostly into the clear air above it, so that he leaves a clearing in it that fills back in. It thins with the
// churn squared, so the faint churn at the clearing's edge and at the end of his wake hardly shows: the clearing keeps
// to where he walks and fills back in soon after.
const float COVER_CHURN_LIFT = 0.4;
const float COVER_CHURN_THIN = 12.0;
// What his stirring sweeps along moves no farther than this, or his blade would drag in more cover from behind it than
// it cuts away
const float COVER_SWEPT_MOST = 18.0;
// Points along the ray where its height over the ground is found, crowded toward its end, where it meets the ground,
// and the steps the part of it under the cover's top is marched in
const int COVER_POINTS = 5;
const float COVER_ALONG[COVER_POINTS] = float[](0.0, 0.6, 0.87, 0.97, 1.0);
const int COVER_STEPS = 10;
// A thin layer seen edge-on is far thicker than seen from above, and would lie as a white sheet over all distant
// ground. Like a small cloud, a bank instead looks no thicker than it does from this steep a look (the sine of the
// angle between the ray and the ground), however shallow the look across it.
const float COVER_SHALLOWEST = 0.35;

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

// The pattern's level that uCoverAmount of the ground rises over
float CoverLevel() {
    float share = clamp(uCoverAmount, 0.001, 0.999);
    return 0.5 - COVER_SPREAD * log(share / (1.0 - share));
}

// The bank over a point of the ground
struct CoverBank {
    float thick; // 0 where there is none, to 1 in its thick
    float churn; // How stirred up it is (Air.churn)
    vec2 at;     // The point across and along the wind, on the air the cover drifts in, bent by the curl
};

// dist: how far from the eye xz lies; rise: of the pattern there (CoverPooling, CoverAtEdges)
CoverBank CoverBankAt(vec2 xz, float dist, float rise) {
    Air air = AirAt(xz);
    vec2 flow = FogCarried(air);
    vec2 swept = air.swept * (COVER_SWEPT_MOST / (COVER_SWEPT_MOST + length(air.swept)));
    vec2 q = xz - flow - swept;
    float curl = LatticeNoise((q - FogBoil()) / 350.0 + 5.3) - 0.5;
    float pools = LatticeNoise((xz - flow * COVER_POOL_DRIFT - swept) / COVER_POOL_SIZE + 9.1);
    vec2 at = vec2(dot(q, vec2(-uWindDir.z, uWindDir.x)), dot(q, uWindDir.xz) + curl * COVER_CURL);
    float bands = LatticeNoise(at / COVER_BAND_SIZE);
    float ruffles = LatticeNoise(at / COVER_RUFFLE_SIZE + vec2(13.1, 4.7));
    float far = smoothstep(COVER_BANK_FADE.x, COVER_BANK_FADE.y, dist);
    float pattern = mix(dot(vec3(bands, ruffles, pools), COVER_MIX), 0.5, far) + rise;
    float level = CoverLevel();
    float edge = COVER_EDGE + COVER_FAR_EDGE * far;
    return CoverBank(smoothstep(level - edge, level + edge, pattern), air.churn, at);
}

// The billows at a point r over the ground: about 0 in the folds between them to 1 in their middles. Detail finer than
// the march's steps there would only show as grain, so it fades out.
float CoverBillows(vec2 at, float r, float stepLen) {
    float size = clamp(uCoverHeight * COVER_BILLOW_SIZE, COVER_BILLOW_RANGE.x, COVER_BILLOW_RANGE.y);
    vec2 roll = COVER_ROLL * uFogBoiled;
    vec3 p = vec3(at.x / COVER_BILLOW_LONG, (r - roll.y) / COVER_BILLOW_FLAT, at.y - r * COVER_LEAN - roll.x) / size;
    float lumps = mix(LatticeNoise3(p), 0.5, smoothstep(1.0, 3.0, stepLen / size));
    float strands = 0.5;
    float blur = smoothstep(1.0, 3.0, stepLen / (size * COVER_STRAND_SIZE));
    if (uCoverWisps > 0.0 && blur < 1.0) {
        // Bent by the lumps, they curl around them
        strands = mix(LatticeNoise3(p / COVER_STRAND_SIZE + vec3(lumps * 2.0, 3.7, 7.9 + lumps)), 0.5, blur);
    }
    return smoothstep(0.15, 0.85, mix(lumps, strands, 0.6 * uCoverWisps));
}

// The cover's density r over the ground under a bank whose top is this high there, 0 to about 1
float CoverDensity(CoverBank bank, float billows, float r, float top) {
    float h = r / top;
    if (h >= 1.0) {
        return 0.0;
    }
    float eaten = mix(COVER_EATEN.x, COVER_EATEN.y, h) * (1.0 - billows);
    float left = max(bank.thick * (1.0 - h * h) - eaten, 0.0);
    return left * 2.2 / (1.0 + COVER_CHURN_THIN * bank.churn * bank.churn);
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

CoverRay CoverRayOver(vec3 dir, float start, float end, float tallest) {
    CoverRay ray;
    for (int i = 0; i < COVER_POINTS; i++) {
        ray.t[i] = mix(start, end, COVER_ALONG[i]);
        vec3 p = uEye + dir * ray.t[i];
        vec3 ground = CoverFloor(p, tallest);
        ray.ground[i] = vec3(max(p.y - ground.x, 0.0), ground.yz);
    }
    return ray;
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

// How much of its thickness the cover keeps along this part of the ray (COVER_SHALLOWEST)
float CoverKept(CoverRay ray, vec2 under) {
    float fell = abs(CoverGroundAt(ray, under.y).x - CoverGroundAt(ray, under.x).x);
    return min(max(fell / (under.y - under.x), 0.03) / COVER_SHALLOWEST, 1.0);
}

vec4 GroundCover(vec3 dir, vec2 air, float noise, float atlasTexel) {
    const vec4 NONE = vec4(0.0, 0.0, 0.0, 1.0);
    float start = air.x;
    float end = min(air.y, COVER_RANGE);
    if (end <= start) {
        return NONE;
    }
    float tallest = uCoverHeight * COVER_BANK_HEIGHT.y * (1.0 + CORNER_LIFT * uCornerPooling) *
                    (uStirOn > 0.5 ? 1.0 + COVER_CHURN_LIFT : 1.0);
    CoverRay ray = CoverRayOver(dir, start, end, tallest);
    vec2 under = CoverUnder(ray, tallest);
    if (under.y <= under.x) {
        return NONE;
    }
    // The ray's end, near which most of its steps lie, says how much the cover pools there for all of them
    float pooling = CoverPooling(uEye + dir * end);
    float extinction = uCover * COVER_EXTINCTION * CoverKept(ray, under);
    vec3 ambient = AirAmbient();
    vec3 sunLight = AirSunLight(dir);
    bool sun = Peak(sunLight) > 0.0;
    if (sun) {
        sunLight *= CloudShadow(uEye + dir * under.y);
    }
    vec4 acc = NONE;
    float len = (under.y - under.x) / float(COVER_STEPS);
    for (int k = 0; k < COVER_STEPS && acc.a > 0.02; k++) {
        float t = under.x + len * (float(k) + noise);
        vec3 p = uEye + dir * t;
        vec3 ground = CoverGroundAt(ray, t);
        vec3 edges = CoverAtEdges(ground.yz);
        CoverBank bank = CoverBankAt(p.xz, t, pooling + edges.z);
        float top = uCoverHeight * mix(COVER_BANK_HEIGHT.x, COVER_BANK_HEIGHT.y, bank.thick) * edges.y *
                    (1.0 + COVER_CHURN_LIFT * bank.churn);
        if (bank.thick <= 0.0 || ground.x >= top) {
            continue;
        }
        float billows = CoverBillows(bank.at, ground.x, len);
        float density = CoverDensity(bank, billows, ground.x, top) * edges.x * smoothstep(COVER_NEAR.x, COVER_NEAR.y, t);
        if (density <= 0.0) {
            continue;
        }
        float open = mix(COVER_LIGHT.x, COVER_LIGHT.y, billows * mix(0.5, 1.0, ground.x / top));
        vec3 light = ambient * open + AirLocalLight(p);
        if (sun) {
            // What lies over the point toward the sun dims it
            float above = density * (top - ground.x) * uCover * COVER_EXTINCTION / max(uLightDir.y, 0.3);
            light += sunLight * (CoverShadow(p, atlasTexel) * open * exp(-0.5 * above));
        }
        float absorbed = 1.0 - exp(-density * extinction * len);
        acc.rgb += acc.a * absorbed * light;
        acc.a *= 1.0 - absorbed;
    }
    return acc;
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
const int LAYER_STEPS = 10;
const int HAZE_STEPS = 9;
const int FAR_HAZE_STEPS = 5;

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

// The sun's shafts through the openings of a room, as the dust in its air shows them. A ray that leaves the room for the
// sky has none, as the air out there is all in the sun.
vec3 RoomSunShafts(ViewRay ray, float depth, float noise, float atlasTexel) {
    const float ROOM_AIR = 1.0 / 400.0; // As WINDOW_AIR, thinner as these rooms are large
    const int STEPS = 24;
    if (IsSky(depth)) {
        return vec3(0.0);
    }
    float stepLen = ray.dist / float(STEPS);
    float lit = 0.0;
    for (int k = 0; k < STEPS; k++) {
        lit += AirSunVisibility(uEye + ray.dir * ((float(k) + noise) * stepLen), atlasTexel);
    }
    return uLightColor * (lit * stepLen * ROOM_AIR * ShaftPhase(ray.dir, uLightDir, 0.4) * uRoomShafts);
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
    if (uRoomShafts > 0.0) {
        fragColor.rgb += RoomSunShafts(ray, depth, noise, atlasTexel);
    }
}
)";

} // namespace Fast::PostFxShaders
