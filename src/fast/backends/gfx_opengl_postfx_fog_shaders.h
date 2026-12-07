#pragma once

// GLSL for the fog pass: mist lying on the land and drifting with the wind, a thin cover of it on the ground, god rays,
// and the glow of lights, beams and windows in the air

namespace Fast::PostFxShaders {

// What the mist lies on and how the air moves it, for the mist map and the fog pass. Needs kCore, kWater and kAir.
static const char* kPreludeMist = R"(
uniform sampler2D uNoiseTex;
uniform sampler2D uTerrainMap;
uniform vec4 uTerrainRect;   // World x and z of the map's corner, then 1 / its size along each
uniform float uTerrainBaseY; // The map's heights are relative to this
uniform float uTerrainOn;    // 0 with no floors to map: mist lies at uMistGroundY
uniform float uCoverCanopy;  // How high the grass stands where it grows, which the ground cover lies on
uniform float uMistGroundY;  // Where the mist settles with no map
uniform vec2 uMistSteady;    // How far the steady wind has carried the air the mist drifts in along x and z
uniform float uMistSway;     // How many times as far as the air that bends the plants the gusts sway it
uniform float uMistBoiled;   // Seconds its shapes have changed for, at the rate Mist Sway sets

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

// How far the air has carried mist that moves with a share of it: on with the steady wind, and back and forth with the
// gusts that bend the grass, each layer by its own share. Link's stirring sweeps them on top of that (Air.swept),
// whatever their share.
vec2 MistCarried(Air air, float share) {
    return (uMistSteady + air.carried * uMistSway) * share;
}

// The mist's shapes change as it goes, even where no wind carries it on: the slow curls that bend them drift across
// them at this many world units a second
const vec2 MIST_BOIL = vec2(3.0, -5.0);

vec2 MistBoil() {
    return MIST_BOIL * uMistBoiled;
}
)";

// The mist around the camera seen from above, drawn each frame so that marching through it takes one lookup a step.
// x = the floor it lies on, where a point is over it, y = the lower floor under bridges and roofs (both relative to the
// eye, which keeps them exact in half floats), z = its thickness, about 1 on average, w = where its banks gather, 0
// to 1.
static const char* kMistMapFs = R"(
uniform vec4 uMistMapRect; // World x and z of its corner, world units a texel, 1 / its size in world units

out vec4 fragColor;

const float MIST_SHARE = 0.15;     // Share of the air's motion the wisps move with
const float MIST_BANK_DRIFT = 0.5; // ...and the banks, relative to them
const float MIST_CHURN_THIN = 0.5; // Where Link has stirred the air all the way up, the mist is this much thinner

// Water lifts the floors wherever it lies over them
const float ANY_HEIGHT = 1e30;

void main() {
    vec2 xz = uMistMapRect.xy + gl_FragCoord.xy * uMistMapRect.z;
    vec2 floors = vec2(uMistGroundY);
    if (uTerrainOn > 0.5) {
        floors = TerrainAt(xz).zy;
    }
    floors = vec2(WaterOver(xz, floors.x, ANY_HEIGHT), WaterOver(xz, floors.y, ANY_HEIGHT));
    // Broad banks sway less than the air; it combs them into wisps, curled by a slower swirl that changes their shapes
    Air air = AirAt(xz);
    vec2 flow = MistCarried(air, MIST_SHARE);
    float banks = smoothstep(0.25, 0.75, LatticeNoise((xz - flow * MIST_BANK_DRIFT - air.swept) / 900.0));
    vec2 q = xz - flow - air.swept;
    vec2 c = (q - MistBoil()) / 520.0;
    vec2 curl = vec2(LatticeNoise(c + 3.1), LatticeNoise(c + 71.7)) - 0.5;
    float wisps = LatticeNoise((q + curl * 320.0) / 170.0);
    float thickness = mix(0.2, 1.8, banks * 0.55 + wisps * 0.45) / (1.0 + MIST_CHURN_THIN * air.churn);
    fragColor = vec4(floors - uEye.y, thickness, banks);
}
)";

// World stage, pass 0, at half resolution. rgb = light scattered toward the eye, a = transmittance (how much of the
// scene still shows through).
static const char* kFogFs = R"(
uniform sampler2D uSceneDepth;
uniform sampler2DShadow uShadowMap;
uniform sampler2D uMistMap;
uniform vec4 uMistMapRect;     // World x and z of its corner, world units a texel, 1 / its size in world units
uniform float uMist;           // Scene mist times the density setting
uniform float uMistHeight;     // How quickly it thins above the ground
uniform float uCover;          // Ground cover: the scene's times the density setting
uniform float uCoverHeight;    // How high it reaches above the ground at its thickest
uniform vec2 uCoverFade;       // World units over which it fades in, and the share of it at the camera
uniform float uCoverClumps;    // How much it gathers into the billows, clearing between them, 0 for an even blanket
uniform float uHaze;           // Glow around local lights
uniform float uMistHalo;       // ...and how much more of it the mist around them adds
uniform float uGodRayStrength; // 0 when off
uniform float uShaftHaze;      // How hazy the air is for god rays: 0 for clear air, 1 for a hazy morning
uniform float uShadowDistance;
uniform float uPointStrength;  // The local lights' strength setting

out vec4 fragColor;

// Mist is lit like the surfaces around it: ambient light from all around, and the sun or moon
vec3 MistAmbient() {
    return mix(uAmbientColor, uFogColor, 0.5);
}

// Torches and flames light the mist around them, fading out at their reach
const float MIST_LOCAL_LIGHT = 0.6;

vec3 MistLocalLight(vec3 p) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uPointCount; i++) {
        vec3 d = p - uPointPos[i];
        float reach = PointReach(i);
        float f = max(1.0 - dot(d, d) / (reach * reach), 0.0);
        total += uPointColor[i] * f * f;
    }
    return total * (MIST_LOCAL_LIGHT * uPointStrength);
}

vec3 MistSunLight(vec3 dir) {
    bool sun = uHasSun > 0.5 && uLightDir.y > 0.0;
    return sun ? uLightColor * Phase(0.45, dot(dir, uLightDir)) * 0.5 : vec3(0.0);
}

// Mist hugging the ground, thinning above it. It lies in broad banks that drift slower than the wind, thicker and
// taller where they gather, and the wind combs the banks into wisps that curl as they go. Past MIST_RANGE (from the
// backend, as far as the mist map reaches) the game's own fog takes over.
const float MIST_EXTINCTION = 1.0 / 1800.0; // At full density, at the ground
const float MIST_REFERENCE_HEIGHT = 70.0;   // Mist height the density setting is tuned at
const float MIST_TOP = 4.6;                 // Mist heights above the ground where the layer has thinned to 1%
const float MIST_TALLEST_BANK = 1.4;        // Tallest bank, relative to the mist height

// The mist map (kMistMapFs) where a point lies: x = the floor the mist lies on where the point is over it, y = the lower
// floor under bridges and roofs, z = its thickness, w = where its banks gather
vec4 MistMapAt(vec2 xz) {
    vec4 m = textureLod(uMistMap, (xz - uMistMapRect.xy) * uMistMapRect.w, 0.0);
    return vec4(m.xy + uEye.y, m.zw);
}

float MistFloor(vec3 p) {
    return FloorUnder(p.y, MistMapAt(p.xz).xy);
}

// Flattening the layer packs the same mist closer to the ground; raising it spreads it out more gently
float MistThickness() {
    float ratio = MIST_REFERENCE_HEIGHT / uMistHeight;
    return ratio > 1.0 ? ratio : sqrt(ratio);
}

float MistDensity(vec3 p) {
    vec4 m = MistMapAt(p.xz);
    float height = uMistHeight * mix(2.0 - MIST_TALLEST_BANK, MIST_TALLEST_BANK, m.w);
    float layer = exp(-max(p.y - FloorUnder(p.y, m.xy), 0.0) / height);
    return uMist * MIST_EXTINCTION * MistThickness() * layer * m.z;
}

// The stretch of a ray's span in the air (x = start, y = end) under the top of the mist, as high as it lies over the
// ground at the ray's start, middle and end
vec2 MistSpan(vec3 dir, vec2 air) {
    float ground = max(max(MistFloor(uEye + dir * air.x), MistFloor(uEye + dir * mix(air.x, air.y, 0.5))),
                       MistFloor(uEye + dir * air.y));
    float toTop = ground + MIST_TOP * MIST_TALLEST_BANK * uMistHeight - uEye.y;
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

vec4 MarchMist(vec3 dir, vec2 air, float noise, float atlasTexel) {
    const int STEPS = 12;
    vec2 span = MistSpan(dir, vec2(air.x, min(air.y, MIST_RANGE)));
    if (span.y <= span.x) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }
    float stepLen = (span.y - span.x) / float(STEPS);
    vec3 ambient = MistAmbient();
    vec3 sunLight = MistSunLight(dir);
    bool sun = Peak(sunLight) > 0.0;
    vec3 scatter = vec3(0.0);
    float trans = 1.0;
    for (int i = 0; i < STEPS; i++) {
        float t = span.x + stepLen * (float(i) + noise);
        vec3 p = uEye + dir * t;
        float density = MistDensity(p) * MistRangeFade(t);
        if (density < 1e-7) {
            continue;
        }
        vec3 light = ambient + MistLocalLight(p);
        if (sun) {
            float shadow = uShadowsValid > 0.5 ? FarCascadeTap(uShadowMap, p, atlasTexel) : 1.0;
            light += sunLight * shadow * CloudShadow(p);
        }
        float absorbed = 1.0 - exp(-density * stepLen);
        scatter += trans * absorbed * light;
        trans *= 1.0 - absorbed;
    }
    return vec4(scatter, trans);
}

// Ground cover: mist lying only a little deep on the ground, streaming along with the wind faster than the mist above
// and pooling in slow patches. It is thickest at the ground and thins to nothing at its top. Too thin to march, it is
// integrated exactly over stretches of the ray, crowded toward the ray's end where the ray meets the ground, along each
// of which the height over the ground changes evenly.
const float COVER_RANGE = 6000.0;
const float COVER_EXTINCTION = 1.0 / 100.0; // At full density, at the ground
const float COVER_POOL_DRIFT = 0.25;       // Share of the streaks' motion the patches move with (COVER_SHARE)
const float COVER_TALLEST = 1.4;           // Tallest patch, relative to the cover's height
// Where Link has stirred it all the way up, the cover is kicked up this many times taller and thinned out this many
// times, mostly into the clear air above it, so that he leaves a clearing in it that fills back in. It thins with the
// churn squared, so the faint churn at the clearing's edge and at the end of his wake hardly shows: the clearing keeps
// to where he walks and fills back in soon after. What is left of it there is torn into wisps (COVER_WISP_SIZE world
// units across) that his swirls twist as they turn.
const float COVER_CHURN_LIFT = 1.0;
const float COVER_CHURN_THIN = 12.0;
const float COVER_WISP_SIZE = 30.0;
const int COVER_POINTS = 5;
const float COVER_ALONG[COVER_POINTS] = float[](0.0, 0.6, 0.87, 0.97, 1.0);

// Billows: the cover's top rolls in lumps, broad ones with smaller ones riding on them, each moving with its own share
// of the air so that they roll over one another as the gusts pass. The cover's slow curl (CoverSwirl) bends them and,
// drifting across them (MistBoil), keeps changing their shapes. The smaller ones fade out with distance, and finer ones
// still show near the camera, so that none of them shimmer far off.
const vec2 BILLOW_SHARES = vec2(0.6, 0.85); // Shares of the air's motion the broad and the smaller ones move with
const float BILLOW_HEIGHT = 0.6;  // How far they raise and lower the cover's top, as a share of its height
const float BILLOW_RELIEF = 6.0;  // How much steeper they are taken to be for lighting than their height makes them
const float BILLOW_SUN = 0.8;     // How much more sun their sunward sides catch than flat cover, their far sides less
const float BILLOW_HOLLOW = 0.3;  // How much less light reaches the hollows between them, how much more their crests
// The cover gathers into the billows, clearing from the hollows between them (uCoverClumps): thinning to nothing below
// the first level of Billows and full above the second, thicker by the last so that it is as thick on the whole
const vec3 BILLOW_CLUMP = vec3(0.44, 0.56, 2.0);
// World units from the camera over which the smaller ones fade out, the finest, and the gathering into clumps, so that
// far off, where a look passes through many of them, the cover is an even blanket
const vec2 BILLOW_SMALL_FADE = vec2(1500.0, 3000.0);
const vec2 BILLOW_FINE_FADE = vec2(400.0, 1200.0);
const vec2 BILLOW_CLUMP_FADE = vec2(3000.0, 6000.0);

// The cover's slow patterns where it lies: x = the curl that bends its streaks, y = its pools, both about -0.5 to 0.5
vec2 CoverSwirl(vec2 xz, Air air) {
    vec2 flow = MistCarried(air, COVER_SHARE);
    return vec2(LatticeNoise((xz - flow - air.swept - MistBoil()) / 350.0 + 5.3),
                LatticeNoise((xz - flow * COVER_POOL_DRIFT - air.swept) / 700.0 + 9.1)) -
           0.5;
}

// 0 to 1, 0.5 on average. detail: how much of the smaller and the finest ones show, and how much the cover gathers
// into them (BillowDetail).
float Billows(vec2 xz, Air air, vec2 swirl, vec3 detail) {
    vec2 broad = xz - air.swept - MistCarried(air, BILLOW_SHARES.x) + swirl * 90.0;
    float b = LatticeNoise(broad / 120.0 + 31.3);
    if (detail.x > 0.0) {
        vec2 small = xz - air.swept - MistCarried(air, BILLOW_SHARES.y) + swirl * 50.0;
        b = mix(b, b * 0.6 + LatticeNoise(small / 50.0 + 47.9) * 0.4, detail.x);
        if (detail.y > 0.0) {
            b += (LatticeNoise(small / 20.0 + 3.7) - 0.5) * 0.35 * detail.y;
        }
    }
    return clamp(b, 0.0, 1.0);
}

vec3 BillowDetail(float dist) {
    return 1.0 - vec3(smoothstep(BILLOW_SMALL_FADE.x, BILLOW_SMALL_FADE.y, dist),
                      smoothstep(BILLOW_FINE_FADE.x, BILLOW_FINE_FADE.y, dist),
                      smoothstep(BILLOW_CLUMP_FADE.x, BILLOW_CLUMP_FADE.y, dist));
}

// How thick the cover is in the billow b, relative to an even blanket: thin to nothing in the hollows between them
float BillowClump(float b, float detail) {
    float clump = smoothstep(BILLOW_CLUMP.x, BILLOW_CLUMP.y, b) * BILLOW_CLUMP.z;
    return mix(1.0, clump, uCoverClumps * detail);
}

// How the billows where a ray meets the cover shape the light on it: x = the sun's, y = the sky's. Their sunward sides
// catch more sun and their far sides less; their crests more of both, and the hollows between them less.
vec2 BillowShade(vec2 xz, vec3 detail) {
    const float E = 8.0; // World units between the points their slope is taken from
    Air air = AirAt(xz);
    vec2 swirl = CoverSwirl(xz, air);
    float b = Billows(xz, air, swirl, detail);
    vec2 slope = vec2(Billows(xz + vec2(E, 0.0), air, swirl, detail), Billows(xz + vec2(0.0, E), air, swirl, detail));
    slope = (slope - b) / E * (uCoverHeight * 2.0 * BILLOW_HEIGHT * BILLOW_RELIEF);
    vec3 n = normalize(vec3(-slope.x, 1.0, -slope.y));
    float sky = 1.0 + BILLOW_HOLLOW * (b - 0.5) * 2.0;
    float sun = 1.0 + BILLOW_SUN * clamp((dot(n, uLightDir) - uLightDir.y) * 2.0, -1.0, 1.0);
    return vec2(sun * sky, sky);
}

// x = density, about 1 on average, y = height, relative to the setting. detail: as for Billows.
vec2 CoverShapeAt(vec2 xz, vec3 detail) {
    Air air = AirAt(xz);
    vec2 swirl = CoverSwirl(xz, air);
    float pools = swirl.y + 0.5;
    vec2 q = xz - MistCarried(air, COVER_SHARE) - air.swept;
    // Streaks are drawn out along the wind and bent by a slower curl
    vec2 wind = vec2(dot(q, WIND_DIR.xz), dot(q, vec2(-WIND_DIR.z, WIND_DIR.x)));
    float streaks = LatticeNoise(vec2(wind.x / 240.0, (wind.y + swirl.x * 180.0) / 60.0));
    float n = smoothstep(0.2, 0.8, streaks * 0.55 + pools * 0.45);
    float density = mix(0.05, 1.95, n);
    if (air.churn > 0.01) {
        float wisps = LatticeNoise(q / COVER_WISP_SIZE + 17.3);
        density *= mix(1.0, wisps * 2.0, min(air.churn * 2.0, 1.0)) / (1.0 + COVER_CHURN_THIN * air.churn * air.churn);
    }
    float b = Billows(xz, air, swirl, detail);
    density *= BillowClump(b, detail.z);
    float billows = mix(1.0 - BILLOW_HEIGHT, 1.0 + BILLOW_HEIGHT, b);
    return vec2(density,
                mix(2.0 - COVER_TALLEST, COVER_TALLEST, pools) * billows * (1.0 + COVER_CHURN_LIFT * air.churn));
}

// A look across distant ground passes through far more of the cover than a look down at it nearby, so left alone it
// builds up without end. Instead it fades in from its near share at the camera to its full look at the fade distance,
// and holds there. Its full look is as thick as it would be COVER_FULL away.
const float COVER_FULL = 1500.0;

float CoverFade(float dist) {
    dist = max(dist, 1.0);
    return COVER_FULL / dist * mix(uCoverFade.y, 1.0, min(dist / uCoverFade.x, 1.0));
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

// The cover lies thin enough that the light reaching it changes little along the stretches a ray crosses it in, so it is
// lit once, where most of what the ray meets of it lies
vec4 GroundCover(vec3 dir, vec2 air, float atlasTexel) {
    float start = air.x;
    float end = min(air.y, COVER_RANGE);
    if (end <= start) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }
    float tallest = uCoverHeight * COVER_TALLEST * (1.0 + BILLOW_HEIGHT) * (1.0 + COVER_CHURN_LIFT);
    float depth = 0.0;
    vec3 center = vec3(0.0);
    float prevT = start;
    vec3 prevP = uEye + dir * start;
    float prevRel = max(prevP.y - CoverFloor(prevP), 0.0);
    for (int i = 1; i < COVER_POINTS; i++) {
        float t = mix(start, end, COVER_ALONG[i]);
        vec3 p = uEye + dir * t;
        float rel = max(p.y - CoverFloor(p), 0.0);
        float len = t - prevT;
        if (min(rel, prevRel) < tallest && len > 0.0) {
            vec3 low = rel < prevRel ? p : prevP;
            float lowT = rel < prevRel ? t : prevT;
            vec2 shape = CoverShapeAt(low.xz, BillowDetail(lowT));
            float top = uCoverHeight * shape.y;
            // Faded by how far off its own cover lies, which may be far nearer than the ray's end
            float stretch =
                uCover * COVER_EXTINCTION * shape.x * CoverIntegral(prevRel, rel, len, top) * CoverFade(lowT);
            // Lit halfway up the layer
            low.y += top * 0.5 - min(rel, prevRel);
            center += low * stretch;
            depth += stretch;
        }
        prevT = t;
        prevP = p;
        prevRel = rel;
    }
    if (depth < 1e-5) {
        return vec4(0.0, 0.0, 0.0, 1.0);
    }
    center /= depth;
    vec2 shade = BillowShade(center.xz, BillowDetail(distance(center, uEye)));
    vec3 light = MistAmbient() * shade.y + MistLocalLight(center);
    vec3 sunLight = MistSunLight(dir);
    if (Peak(sunLight) > 0.0) {
        light += sunLight * shade.x * CoverShadow(center, atlasTexel) * CloudShadow(center);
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
        total += uPointColor[i] * glow * (uHaze + uMistHalo * mist);
    }
    return total;
}

// God rays: sun light scattered toward the eye by a haze in the air, where trees, buildings and clouds don't shade it.
// The haze thins with height above the ground, high enough to fill the air under trees.
const float SHAFT_RANGE = 4000.0;           // Shafts are marched this far, where the near shadows can show them
const float SHAFT_FAR_RANGE = 10000.0;      // ...then only cloud shadows, more coarsely, up to here
const float SHAFT_HAZE_HEIGHT = 700.0;      // Height over which the haze thins by e
const float SHAFT_EXTINCTION = 1.0 / 3500.0; // At full haze, at the ground
const float SHAFT_FAR_HAZE = 0.35;          // Share of the haze left past the shafts, where the game's fog takes over

// floorY: the ground under p, smoothed; the haze thins too slowly with height to show the ground's lesser bumps
float ShaftHazeDensity(vec3 p, float floorY) {
    return uShaftHaze * SHAFT_EXTINCTION * exp(-max(p.y - floorY, 0.0) / SHAFT_HAZE_HEIGHT);
}

// Sun reaching a point in the air past trees and buildings: the near cascade where it covers the point, so the shadows
// of trees and posts resolve into shafts, then the far one. The cascades are orthographic, so a point along the ray
// has its coordinates in each blended from those of the ray's ends.
float ShaftShadow(vec3 nearUvz, vec3 farUvz, float atlasTexel) {
    const float NEAR_BIAS = 0.0005;
    if (CascadeEdge(nearUvz) > 0.0) {
        return AtlasTap(uShadowMap, 0, nearUvz.xy, nearUvz.z - NEAR_BIAS, atlasTexel);
    }
    return CascadeEdge(farUvz) > 0.0 ? AtlasTap(uShadowMap, 1, farUvz.xy, farUvz.z - FAR_CASCADE_BIAS, atlasTexel)
                                     : 1.0;
}

// rgb = light scattered toward the eye, a = transmittance. Steps crowd toward the eye, where shafts are sharpest.
// Cloud shadows change over thousands of units, so across the near steps they blend between the two ends.
// Only the stretch of each step in the air (from air.x to air.y along the ray) holds any haze.
vec4 GodRays(vec3 dir, vec2 air, float noise, float atlasTexel) {
    const int STEPS = 16;
    const int FAR_STEPS = 6;
    vec3 sun = uLightColor * ShaftPhase(dir, uLightDir, 0.2) * uGodRayStrength;
    vec3 ambient = uAmbientColor * 0.1;
    vec3 scatter = vec3(0.0);
    float trans = 1.0;
    float nearEnd = min(air.y, min(SHAFT_RANGE, uShadowDistance));
    vec3 end = uEye + dir * nearEnd;
    vec3 nearUvz[2] = vec3[](ShadowCoord(0, uEye), ShadowCoord(0, end));
    vec3 farUvz[2] = vec3[](ShadowCoord(1, uEye), ShadowCoord(1, end));
    vec2 clouds = vec2(CloudShadow(uEye), CloudShadow(end));
    vec2 floors = vec2(MistFloor(uEye), MistFloor(end));
    float prevT = 0.0;
    for (int i = 0; i < STEPS; i++) {
        float f = (float(i) + noise) / float(STEPS);
        float t = nearEnd * f * f;
        float along = f * f;
        float density = ShaftHazeDensity(uEye + dir * t, mix(floors.x, floors.y, along));
        float absorbed = 1.0 - exp(-density * max(t - max(prevT, air.x), 0.0));
        float lit = ShaftShadow(mix(nearUvz[0], nearUvz[1], along), mix(farUvz[0], farUvz[1], along), atlasTexel) *
                    mix(clouds.x, clouds.y, along);
        scatter += trans * absorbed * (sun * lit + ambient);
        trans *= 1.0 - absorbed;
        prevT = t;
    }
    // Past the near shadows, gaps in the clouds still light the haze in broad beams
    float farEnd = min(air.y, SHAFT_FAR_RANGE);
    float farStep = (farEnd - nearEnd) / float(FAR_STEPS);
    for (int i = 0; i < FAR_STEPS && farStep > 0.0; i++) {
        vec3 p = uEye + dir * (nearEnd + farStep * (float(i) + noise));
        float inAir = clamp(nearEnd + farStep * float(i + 1) - air.x, 0.0, farStep);
        float absorbed = 1.0 - exp(-ShaftHazeDensity(p, floors.y) * SHAFT_FAR_HAZE * inAir);
        scatter += trans * absorbed * (sun * CloudShadow(p) + ambient);
        trans *= 1.0 - absorbed;
    }
    return vec4(scatter, trans);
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
    int plane;
    ray.dist = WaterDistance(ray.dir, ray.dist, plane);
    vec2 air = vec2(WaterExit(ray.dir, ray.dist), ray.dist);

    // The cover lies farthest along the ray, on the ground it ends at, with the mist in front of it
    if (uCover > 0.0) {
        fragColor = GroundCover(ray.dir, air, atlasTexel);
    }
    if (uMist > 0.0) {
        fragColor = InFront(MarchMist(ray.dir, air, noise, atlasTexel), fragColor);
    }
    if (uPointCount > 0 && (uHaze > 0.0 || uMistHalo > 0.0)) {
        fragColor.rgb += MistHalos(ray.dir, ray.dist);
    }
    if (uGodRayStrength > 0.0 && uShaftHaze > 0.0) {
        fragColor = InFront(GodRays(ray.dir, air, noise, atlasTexel), fragColor);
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
