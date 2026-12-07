#pragma once

// GLSL for the fog pass: mist lying on the land, a thin cover of it on the ground and a few thick banks of it, drifting
// with the wind, god rays, and the glow of lights, beams and windows in the air

namespace Fast::PostFxShaders {

// What the mist lies on and how the air moves the cover and the banks, for the mist map and the fog pass. Needs kCore,
// kWater and kAir.
static const char* kPreludeMist = R"(
uniform sampler2D uNoiseTex;
uniform sampler2D uTerrainMap;
uniform vec4 uTerrainRect;   // World x and z of the map's corner, then 1 / its size along each
uniform float uTerrainBaseY; // The map's heights are relative to this
uniform float uTerrainOn;    // 0 with no floors to map: mist lies at uMistGroundY
uniform float uCoverCanopy;  // How high the grass stands where it grows, which the ground cover lies on
uniform float uMistGroundY;  // Where the mist settles with no map
uniform vec2 uFogSteady;     // How far the steady wind has carried the air the fog drifts in along x and z
uniform float uFogSway;      // How many times as far as the air that bends the plants the gusts sway it
uniform float uFogBoiled;    // Seconds its shapes have changed for, at the rate Fog Sway sets

// ValueNoise from lattice values in a texture: the filter does the blend, with its weights eased the same way
float LatticeNoise(vec2 p) {
    const float NOISE_SIZE = 256.0;
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return textureLod(uNoiseTex, (i + f + 0.5) / NOISE_SIZE, 0.0).r;
}

// The scene's ground from above (PostFxTerrainMap): x = the highest floor, y = the lowest, z = the highest smoothed,
// w = how much of the highest is grass
vec4 TerrainAt(vec2 xz) {
    vec4 t = textureLod(uTerrainMap, (xz - uTerrainRect.xy) * uTerrainRect.zw, 0.0);
    return vec4(t.xyz + uTerrainBaseY, t.w);
}

const float FLOOR_MARGIN = 8.0; // A point this far under the highest floor still stands on it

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

const float NO_FLOOR = -1e9;
const float COVER_LEDGE = 40.0; // Neighboring texels' floors this far apart in height are a ledge, not a slope

// The terrain map's four texels around texel coordinate c + 1, in textureGather's order: (0, 1), (1, 1), (1, 0),
// (0, 0). x = the highest floors, y = the lowest, z = the grass shares (PostFxTerrainMap::kNoFloor where no floor lies).
mat3x4 TerrainQuad(vec2 c) {
#if __VERSION__ < 400 // textureGather with a component, as here, needs GLSL 4.00
    ivec2 last = textureSize(uTerrainMap, 0) - 1;
    ivec2 i = ivec2(c);
    vec4 a = texelFetch(uTerrainMap, clamp(i + ivec2(0, 1), ivec2(0), last), 0);
    vec4 b = texelFetch(uTerrainMap, clamp(i + ivec2(1, 1), ivec2(0), last), 0);
    vec4 d = texelFetch(uTerrainMap, clamp(i + ivec2(1, 0), ivec2(0), last), 0);
    vec4 e = texelFetch(uTerrainMap, clamp(i, ivec2(0), last), 0);
    return mat3x4(vec4(a.x, b.x, d.x, e.x), vec4(a.y, b.y, d.y, e.y), vec4(a.w, b.w, d.w, e.w));
#else
    vec2 uv = (c + 1.0) / vec2(textureSize(uTerrainMap, 0));
    return mat3x4(textureGather(uTerrainMap, uv, 0), textureGather(uTerrainMap, uv, 1),
                  textureGather(uTerrainMap, uv, 3));
#endif
}

// What the ground cover lies on under a point: the ground, or the top of the grass where grass grows. The grass is
// only drawn so far out, and past it the cover lies as high as on the grass, which hides where it ends. Each of the
// four texels around the point offers the floor under the point it holds, if any: none where no floor lies, as under a
// wall, or where its floors are all above the point. The highest is the one it lies on, blended with those that lie
// near it, so the cover follows slopes smoothly; filtering the map instead would lay it on walls, between a ledge and
// the ground below it.
float CoverFloor(vec3 p) {
    if (uTerrainOn < 0.5) {
        return uMistGroundY;
    }
    vec2 g = (p.xz - uTerrainRect.xy) * uTerrainRect.zw * vec2(textureSize(uTerrainMap, 0)) - 0.5;
    vec2 c = floor(g);
    vec2 f = g - c;
    mat3x4 t = TerrainQuad(c);
    vec4 highest = t[0] + uTerrainBaseY;
    vec4 lowest = t[1] + uTerrainBaseY;
    vec4 floors = mix(mix(vec4(NO_FLOOR), lowest, step(lowest - FLOOR_MARGIN, vec4(p.y))),
                      highest + uCoverCanopy * t[2], step(highest - FLOOR_MARGIN, vec4(p.y)));
    floors = mix(floors, vec4(NO_FLOOR), step(t[2], vec4(-0.5)));
    float top = max(max(floors.x, floors.y), max(floors.z, floors.w));
    vec4 weights = vec4((1.0 - f.x) * f.y, f.x * f.y, f.x * (1.0 - f.y), (1.0 - f.x) * (1.0 - f.y)) *
                   (1.0 - smoothstep(COVER_LEDGE * 0.5, COVER_LEDGE, top - floors));
    // The top floor's own texel may lie a whole texel away, with no weight of its own
    float total = dot(weights, vec4(1.0));
    float ground = total > 1e-6 ? dot(floors, weights) / total : top;
    return WaterOver(p.xz, ground, p.y + FLOOR_MARGIN);
}

// How far the gusts that bend the grass have carried the ground cover's streaks and the fog banks back and forth,
// which move together with a share of the air (FOG_SHARE)
vec2 FogSwayed(Air air) {
    return air.carried * uFogSway * FOG_SHARE;
}

// ...and on top of that how far the steady wind has carried them on. Link's stirring sweeps them on top of both
// (Air.swept).
vec2 FogCarried(Air air) {
    return uFogSteady * FOG_SHARE + FogSwayed(air);
}

// The fog's shapes change as it goes, even where no wind carries it on: the slow curls that bend them drift across
// them at this many world units a second
const vec2 FOG_BOIL = vec2(3.0, -5.0);

vec2 FogBoil() {
    return FOG_BOIL * uFogBoiled;
}
)";

// The floors around the camera seen from above, drawn each frame so that marching through the mist and the fog banks
// takes one lookup a step: x = the floor the mist lies on, where a point is over it, y = the lower floor under bridges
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
uniform float uCoverWisps;     // ...and how much fine detail tears it into wisps, 0 to 1
#ifdef FOG_BANKS
uniform int uBankCount;        // Fog banks near the eye (PlacePostFxFogBanks), nearest first
uniform vec4 uBank[MAX_FOG_BANKS];     // x and z of its middle, its radius, and a seed for its shape, 0 to 1
uniform vec2 uBankSpan[MAX_FOG_BANKS]; // The lowest floor under it and the highest floor or water
uniform float uBankDensity;    // How thick they are
uniform float uBankHeight;     // ...how tall at their thickest
uniform float uBankRise;       // ...and how far they have lifted off the ground and thinned away, 0 to 1
uniform float uBankSway;       // World units the gusts and Link's stirring may carry a bank's shape off its middle
#endif
uniform float uHaze;           // Glow around local lights
uniform float uMistHalo;       // ...and how much more of it the mist around them adds
uniform float uShaftHaze;      // How hazy the air is, which the sun lights into shafts: 0 for god rays off
uniform float uPointStrength;  // The local lights' strength setting

out vec4 fragColor;

// The haze, the mist and the ground cover are the same air and are lit alike: by the light from all around, as the
// surfaces around them are, by torches and flames, and by the sun or moon where it reaches them, scattered onward more
// than to the sides
vec3 AirAmbient() {
    return mix(uAmbientColor, uFogColor, 0.5);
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

// The sun reaching a point in the air past trees, buildings and clouds: the near cascade where it covers the point, so
// the shadows of trees and posts show as shafts, then the far one
float AirSunVisibility(vec3 p, float atlasTexel) {
    const float NEAR_BIAS = 0.0005;
    float lit = 1.0;
    if (uShadowsValid > 0.5) {
        vec3 uvz = ShadowCoord(0, p);
        lit = CascadeEdge(uvz) > 0.0 ? AtlasTap(uShadowMap, 0, uvz.xy, uvz.z - NEAR_BIAS, atlasTexel)
                                     : FarCascadeTap(uShadowMap, p, atlasTexel);
    }
    return lit * CloudShadow(p);
}

// Mist hugging the ground, thinning above it, the same everywhere: a look across it passes through so much of it that
// any shape in it would even out. Past MIST_RANGE (from the backend, as far as the mist map reaches) the game's own fog
// takes over.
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
const float COVER_EXTINCTION = 1.0 / 20.0; // At the ground in the thick of a patch, at density 1
const float COVER_POOL_DRIFT = 0.25;       // Share of the streaks' motion the pools move with
// Where its patches lie: broad blobs about COVER_BLOB_SIZE world units across and the slower, wider pools make a
// pattern about 0.5 on average, and the cover lies where it rises over a level set by the amount, fading in over COVER_EDGE
// either side of it, so that its patches have soft edges. Within a patch, streaks drawn out along the wind make it
// thicker and thinner. Far off, where a look across the ground would skip over patches, they even out: the pattern
// fades to its average and the edges widen by COVER_FAR_EDGE, from COVER_PATCH_FADE.x to .y patch sizes away.
const float COVER_BLOB_SIZE = 180.0;
const float COVER_POOL_SIZE = 700.0;
const float COVER_EDGE = 0.12;
const float COVER_FAR_EDGE = 0.15;
const vec2 COVER_PATCH_FADE = vec2(16.0, 32.0);
// Cold mist settles in hollows and at the foot of walls and steps, and runs off hilltops and the edges of ledges: per
// world unit the ground lies under the land around it, the pattern rises this much, by at most COVER_POOL_MOST
const float COVER_POOLING = 1.0 / 400.0;
const float COVER_POOL_MOST = 0.1;
// A patch stands this tall at its edge and in its thick, relative to the height setting, and its top rolls up and down
// by COVER_LUMPS of it with its streaks
const vec2 COVER_PATCH_HEIGHT = vec2(0.3, 1.2);
const float COVER_LUMPS = 0.35;
// Wisps: finer detail that tears the patches into strands, COVER_WISP_SIZE world units across, fading out with
// distance from COVER_WISP_FADE.x to .y, where they would only shimmer
const float COVER_WISP_SIZE = 30.0;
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
vec2 CoverSwirl(vec2 xz, Air air) {
    vec2 flow = FogCarried(air);
    return vec2(LatticeNoise((xz - flow - air.swept - FogBoil()) / 350.0 + 5.3),
                LatticeNoise((xz - flow * COVER_POOL_DRIFT - air.swept) / COVER_POOL_SIZE + 9.1)) -
           0.5;
}

// How much lower the ground at xz lies than the land around it, as a rise in the cover's pattern
float CoverPooling(vec2 xz) {
    if (uTerrainOn < 0.5) {
        return 0.0;
    }
    vec4 t = TerrainAt(xz);
    return clamp((t.z - t.x) * COVER_POOLING, -COVER_POOL_MOST, COVER_POOL_MOST);
}

// The pattern's level the cover lies over: about half the ground at amount 0.5, none at 0, nearly all at 1
float CoverLevel() {
    return 0.5 + (0.5 - uCoverAmount) * 0.9;
}

// x = density, 0 to about 1, y = height, relative to the setting. dist: how far from the eye xz lies; pooling: the
// ground's (CoverPooling).
vec2 CoverShapeAt(vec2 xz, float dist, float pooling) {
    Air air = AirAt(xz);
    vec2 swirl = CoverSwirl(xz, air);
    float pools = swirl.y + 0.5;
    vec2 q = xz - FogCarried(air) - air.swept;
    // Streaks are drawn out along the wind and bent by a slower curl
    vec2 wind = vec2(dot(q, WIND_DIR.xz), dot(q, vec2(-WIND_DIR.z, WIND_DIR.x)));
    float blobs = LatticeNoise((q + swirl * 60.0) / COVER_BLOB_SIZE + 23.1);
    float far = smoothstep(COVER_PATCH_FADE.x, COVER_PATCH_FADE.y, dist / COVER_BLOB_SIZE);
    float pattern = mix(blobs * 0.55 + pools * 0.45, 0.5, far) + pooling;
    float level = CoverLevel();
    float edge = COVER_EDGE + COVER_FAR_EDGE * far;
    float thick = smoothstep(level - edge, level + edge, pattern);
    if (thick <= 0.0) {
        return vec2(0.0, 1.0);
    }
    float streaks = LatticeNoise(vec2(wind.x / 240.0, (wind.y + swirl.x * 180.0) / 60.0));
    float height = mix(COVER_PATCH_HEIGHT.x, COVER_PATCH_HEIGHT.y, thick) * (1.0 + (streaks - 0.5) * 2.0 * COVER_LUMPS);
    float density = thick * mix(0.35, 1.65, streaks);
    float wisps = uCoverWisps * (1.0 - smoothstep(COVER_WISP_FADE.x, COVER_WISP_FADE.y, dist));
    float churn = min(air.churn * 2.0, 1.0);
    float tear = max(wisps, churn);
    if (tear > 0.0) {
        float strands = LatticeNoise((q + swirl * 40.0) / COVER_WISP_SIZE + 17.3);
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
    const float NEAR_BIAS = 0.0005;
    if (uShadowsValid < 0.5) {
        return 1.0;
    }
    float lift = 2.0 / max(uLightDir.y, 0.08);
    vec3 uvz = ShadowCoord(0, p + uLightDir * uShadowTexel[0] * lift);
    if (CascadeEdge(uvz) > 0.0) {
        return AtlasTap(uShadowMap, 0, uvz.xy, uvz.z - NEAR_BIAS, atlasTexel);
    }
    return FarCascadeTap(uShadowMap, p + uLightDir * uShadowTexel[1] * lift, atlasTexel);
}

// The ray's height over the ground at the points along it (COVER_ALONG), between which it changes evenly
struct CoverRay {
    float t[COVER_POINTS];
    float rel[COVER_POINTS];
};

float CoverRelAt(CoverRay r, float t) {
    for (int i = 1; i < COVER_POINTS; i++) {
        if (t <= r.t[i] || i == COVER_POINTS - 1) {
            return mix(r.rel[i - 1], r.rel[i], clamp((t - r.t[i - 1]) / max(r.t[i] - r.t[i - 1], 1e-3), 0.0, 1.0));
        }
    }
    return r.rel[COVER_POINTS - 1];
}

// The part of the ray under the cover's top: from where it first comes down under it to where it last is under it
vec2 CoverUnder(CoverRay r, float tallest) {
    vec2 under = vec2(-1.0);
    for (int i = 1; i < COVER_POINTS; i++) {
        float r0 = r.rel[i - 1], r1 = r.rel[i];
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
    float tallest = uCoverHeight * COVER_PATCH_HEIGHT.y * (1.0 + COVER_LUMPS) * (1.0 + COVER_CHURN_LIFT);
    CoverRay ray;
    for (int i = 0; i < COVER_POINTS; i++) {
        ray.t[i] = mix(start, end, COVER_ALONG[i]);
        vec3 p = uEye + dir * ray.t[i];
        ray.rel[i] = max(p.y - CoverFloor(p), 0.0);
    }
    vec2 under = CoverUnder(ray, tallest);
    if (under.y <= under.x) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }
    // The pieces lie near where the ray meets the ground, which says how much the cover pools there for all of them
    float pooling = CoverPooling((uEye + dir * end).xz);
    float depth = 0.0;
    vec3 center = vec3(0.0);
    vec2 crossed = vec2(0.0); // How far the ray rose or fell over the ground under the cover's top, and how far it went
    float len = (under.y - under.x) / float(COVER_PIECES);
    for (int k = 0; k < COVER_PIECES; k++) {
        float t0 = under.x + len * float(k);
        float r0 = CoverRelAt(ray, t0);
        float r1 = CoverRelAt(ray, t0 + len);
        crossed += vec2(abs(r1 - r0), len);
        if (min(r0, r1) >= tallest) {
            continue;
        }
        float at = t0 + len * noise;
        vec3 s = uEye + dir * at;
        vec2 shape = CoverShapeAt(s.xz, at, pooling);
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

// a in front of b along the ray
vec4 InFront(vec4 a, vec4 b) {
    return vec4(b.rgb * a.a + a.rgb, a.a * b.a);
}

#ifdef FOG_BANKS
// Fog banks: a few thick clouds of mist lying on the ground here and there, each a lumpy dome that billows and tears at
// its edges, and settles over the land under it as the mist does. They move with the ground cover: the backend lays
// them where the steady wind has carried them, the gusts sway them back and forth and Link's stirring sweeps and thins
// them. As they rise, they lift off the ground, spread taller and thin away.
const float BANK_EXTINCTION = 1.0 / 30.0; // In the thick of one, at density 1
const int BANK_STEPS = 8;
const float BANK_BILLOW_SIZE = 70.0;  // World units across its billows
const float BANK_SOFT = 0.45;         // Share of its outline, from its middle out, that is thick before it thins out
const float BANK_FLAT_BASE = 0.3;     // Lifted off the ground, its underside is this much flatter than its top
const float BANK_RISE_LIFT = 0.8;     // Risen all the way, it has lifted this many of its heights off the ground...
const float BANK_RISE_SPREAD = 0.6;   // ...and grown this much taller
const float BANK_CHURN_THIN = 4.0;    // Where Link has stirred the air all the way up, it is this many times thinner
const float BANK_SHADED = 0.6;        // Share of the sun's light that reaches its foot, through itself

// x = how tall the banks stand over their base, y = how far their base has lifted off the ground
vec2 BankHeight() {
    return uBankHeight * vec2(1.0 + BANK_RISE_SPREAD * uBankRise, BANK_RISE_LIFT * uBankRise);
}

// Where a ray from the eye passes through the bounds of bank i, a standing cylinder from the lowest floor under it to
// as high as it may reach: x = enter, y = leave
vec2 BankBounds(vec3 dir, int i) {
    vec4 b = uBank[i];
    vec2 height = BankHeight();
    float reach = b.z * (1.0 + BANK_LUMPS) + uBankSway;
    vec2 o = uEye.xz - b.xy;
    float a = dot(dir.xz, dir.xz);
    float h = dot(o, dir.xz);
    float c = dot(o, o) - reach * reach;
    vec2 t = vec2(-1e30, 1e30);
    if (a > 1e-8) {
        float disc = h * h - a * c;
        if (disc <= 0.0) {
            return vec2(0.0);
        }
        t = (vec2(-h) + vec2(-1.0, 1.0) * sqrt(disc)) / a;
    } else if (c > 0.0) {
        return vec2(0.0);
    }
    vec2 span = uBankSpan[i] + vec2(0.0, (height.x + height.y) * (1.0 + BANK_LUMPS));
    if (abs(dir.y) > 1e-5) {
        vec2 ty = (span - uEye.y) / dir.y;
        return vec2(max(t.x, min(ty.x, ty.y)), min(t.y, max(ty.x, ty.y)));
    }
    return uEye.y >= span.x && uEye.y <= span.y ? t : vec2(0.0);
}

// How thick bank i is at p, about 0 to 1.5, this high above the floor. air: the air where the ray crosses it, which
// changes little across it
float BankShape(int i, vec3 p, float above, Air air) {
    vec4 b = uBank[i];
    vec2 height = BankHeight();
    vec2 local = p.xz - b.xy - FogSwayed(air) - air.swept;
    float y = above - height.y;
    // Billows that change with height, so that its sides don't streak up and down, and churn as it goes
    vec2 q = (local - FogBoil()) / BANK_BILLOW_SIZE + b.w * vec2(517.0, 193.0) + vec2(y, -y) * (0.7 / BANK_BILLOW_SIZE);
    float billows = LatticeNoise(q) * 0.65 + LatticeNoise(q * 2.3 + 11.7) * 0.35;
    // A dome over its base, with a flatter underside once it lifts off the ground, its outline pushed out and in by the
    // billows
    float up = y >= 0.0 ? y / height.x : -y / (height.x * BANK_FLAT_BASE);
    float outline = length(vec2(length(local) / b.z, up)) + (billows - 0.5) * 2.0 * BANK_LUMPS;
    float thick = (1.0 - smoothstep(BANK_SOFT, 1.0, outline)) * mix(0.5, 1.5, billows);
    return thick / (1.0 + BANK_CHURN_THIN * air.churn * air.churn);
}

// The banks along a ray's span in the air, x = start, y = end: rgb = light scattered toward the eye, a = transmittance.
// Each is lit once, where most of what the ray meets of it lies. at: how far along the ray the nearest of them lies, so
// that the mist can be set in front of and behind them (1e30 for none).
vec4 FogBanks(vec3 dir, vec2 air, float noise, float atlasTexel, out float at) {
    vec4 acc = vec4(0.0, 0.0, 0.0, 1.0);
    at = 1e30;
    vec3 sunLight = AirSunLight(dir);
    float height = BankHeight().x;
    for (int i = 0; i < uBankCount; i++) {
        vec2 t = BankBounds(dir, i);
        t = vec2(max(t.x, air.x), min(t.y, min(air.y, MIST_RANGE)));
        if (t.y <= t.x) {
            continue;
        }
        float len = (t.y - t.x) / float(BANK_STEPS);
        Air bankAir = AirAt((uEye + dir * (t.x + t.y) * 0.5).xz);
        float weight = 0.0;
        vec4 center = vec4(0.0); // xyz = where it lies along the ray, w = how high over the ground, weighted by depth
        for (int k = 0; k < BANK_STEPS; k++) {
            float along = t.x + len * (float(k) + noise);
            vec3 p = uEye + dir * along;
            float above = p.y - MistFloor(p);
            if (above < 0.0) {
                continue;
            }
            float piece = BankShape(i, p, above, bankAir) * MistRangeFade(along) * len;
            weight += piece;
            center += vec4(p, above) * piece;
        }
        float depth = weight * uBankDensity * BANK_EXTINCTION;
        if (depth < 1e-4) {
            continue;
        }
        center /= weight;
        vec3 light = AirAmbient() + AirLocalLight(center.xyz);
        if (Peak(sunLight) > 0.0) {
            float through = mix(BANK_SHADED, 1.0, clamp(center.w / height, 0.0, 1.0));
            light += sunLight * AirSunVisibility(center.xyz, atlasTexel) * through;
        }
        float trans = exp(-depth);
        acc = InFront(acc, vec4(light * (1.0 - trans), trans));
        at = min(at, dot(center.xyz - uEye, dir));
    }
    return acc;
}
#endif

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
        total += uPointColor[i] * glow * (uHaze + uMistHalo * mist);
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
    float haze = uShaftHaze * HAZE_EXTINCTION * exp(-above / HAZE_HEIGHT);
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
// layer the first stretch ends where the shafts do. The fog banks (FogBanks) lie at split along it: what lies in front
// of them is marched, then they are laid behind it, then what lies past them, with each stretch's steps shared out
// between the two by length.
const int LAYER_STEPS = 14;
const int HAZE_STEPS = 12;
const int FAR_HAZE_STEPS = 8;

#ifdef FOG_BANKS
// The part of a stretch of the ray (whole) that lies within clip, with its share of the whole's steps, at least one
vec4 MarchPart(vec4 acc, vec3 dir, vec2 whole, vec2 clip, int steps, bool crowded, float noise, vec3 ambient,
               vec3 sunLight, float atlasTexel) {
    vec2 part = vec2(max(whole.x, clip.x), min(whole.y, clip.y));
    if (part.y <= part.x) {
        return acc;
    }
    float share = (part.y - part.x) / max(whole.y - whole.x, 1e-3);
    int partSteps = max(int(ceil(float(steps) * share)), 1);
    return MarchStretch(acc, dir, part, partSteps, crowded, noise, ambient, sunLight, atlasTexel);
}

// The stretches in front of the banks at split, then the banks, then the stretches behind them
vec4 MarchAround(vec3 dir, vec2 nearHaze, vec2 layer, vec2 farHaze, bool layerCrowded, float noise, vec3 ambient,
                 vec3 sunLight, float atlasTexel, float split, vec4 banks) {
    vec4 acc = vec4(0.0, 0.0, 0.0, 1.0);
    vec2 front = vec2(-1e30, split);
    vec2 back = vec2(split, 1e30);
    acc = MarchPart(acc, dir, nearHaze, front, HAZE_STEPS, true, noise, ambient, sunLight, atlasTexel);
    acc = MarchPart(acc, dir, layer, front, LAYER_STEPS, layerCrowded, noise, ambient, sunLight, atlasTexel);
    acc = MarchPart(acc, dir, farHaze, front, FAR_HAZE_STEPS, true, noise, ambient, sunLight, atlasTexel);
    acc = InFront(acc, banks);
    acc = MarchPart(acc, dir, nearHaze, back, HAZE_STEPS, false, noise, ambient, sunLight, atlasTexel);
    acc = MarchPart(acc, dir, layer, back, LAYER_STEPS, false, noise, ambient, sunLight, atlasTexel);
    return MarchPart(acc, dir, farHaze, back, FAR_HAZE_STEPS, false, noise, ambient, sunLight, atlasTexel);
}
#endif

vec4 MarchAir(vec3 dir, vec2 air, float noise, float atlasTexel, float split, vec4 banks) {
    bool haze = uShaftHaze > 0.0;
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
#ifdef FOG_BANKS
    if (split < air.y) {
        return MarchAround(dir, nearHaze, layer, farHaze, layerCrowded, noise, ambient, sunLight, atlasTexel, split,
                           banks);
    }
#endif
    acc = MarchStretch(acc, dir, nearHaze, HAZE_STEPS, true, noise, ambient, sunLight, atlasTexel);
    acc = MarchStretch(acc, dir, layer, LAYER_STEPS, layerCrowded, noise, ambient, sunLight, atlasTexel);
    acc = MarchStretch(acc, dir, farHaze, FAR_HAZE_STEPS, true, noise, ambient, sunLight, atlasTexel);
    return InFront(acc, banks);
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
    int plane;
    ray.dist = WaterDistance(ray.dir, ray.dist, plane);
    vec2 air = vec2(WaterExit(ray.dir, ray.dist), ray.dist);

    // The cover lies farthest along the ray, on the ground it ends at, with the mist in front of it
    if (uCover > 0.0) {
        fragColor = GroundCover(ray.dir, air, noise, atlasTexel);
    }
    // The fog banks and the mist lie in front of the cover, the banks among the mist
    float split = 1e30;
    vec4 banks = vec4(0.0, 0.0, 0.0, 1.0);
#ifdef FOG_BANKS
    banks = FogBanks(ray.dir, air, noise, atlasTexel, split);
#endif
    if (uMist > 0.0 || uShaftHaze > 0.0) {
        fragColor = InFront(MarchAir(ray.dir, air, noise, atlasTexel, split, banks), fragColor);
    } else {
        fragColor = InFront(banks, fragColor);
    }
    if (uPointCount > 0 && (uHaze > 0.0 || uMistHalo > 0.0)) {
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
