#pragma once

// GLSL for the waterfalls post-fx draws in place of the game's: the falling sheet, the white water it churns up where
// it lands in water, and the mist that rises there.

namespace Fast::PostFxShaders {

// The light on water full of air, read by the falls, the foam and the mist, after kPreludeCore
static const char* kWhiteWater = R"(
const float AMBIENT_SCATTER = 1.4; // It gathers light from every side

// Bright light eases toward white water's own brightness, so sunlit foam keeps its shape instead of washing out.
// Strongly colored light, such as the night's, colors it less than what lies around it, so it still reads as white.
// Rooms are often lit so dimly that it would vanish, where the game draws it at a brightness of its own, so there it
// keeps at least INDOOR_LIGHT.
vec3 OnWhiteWater(vec3 light) {
    const float WHITENESS = 0.45;
    const float INDOOR_LIGHT = 0.65;
    light = mix(light, vec3(Luma(light)), WHITENESS);
    light *= uOpenSky < 0.5 ? max(INDOOR_LIGHT / max(Peak(light), 1e-3), 1.0) : 1.0;
    const float KNEE = 0.55;
    const float ROOM = 0.35;
    float peak = Peak(light);
    return peak <= KNEE ? light : light * ((KNEE + ROOM * (1.0 - exp(-(peak - KNEE) / ROOM))) / peak);
}
)";

// What the sheet, the mist torn off it and the water below share: how the sheet is rounded, and how water whitens as it
// falls
static const char* kFallShape = R"(
const float ROUND_SHARE = 0.14;   // Of its width, how far a fall's middle stands out past its sides
const float ROUND_MOST = 80.0;    // World units, at most
const float ROUND_LENGTH = 420.0; // World units below the lip where it has its full shape
const float AIR_FALLEN = 420.0;   // World units of falling that turn about two thirds of the water white

// How far the sheet stands out from the rock. side: -1 to 1 across it.
float RoundedOut(float width, float side, float fallen) {
    return min(width * ROUND_SHARE, ROUND_MOST) * (1.0 - side * side) * smoothstep(0.0, ROUND_LENGTH, fallen);
}

// The share of water that is white once it has fallen this far
float AirAfter(float fallen) {
    return 1.0 - exp(-max(fallen, 0.0) / AIR_FALLEN);
}
)";

// Running water, the same in a pool, over a lip and down a fall: clear water whose ripples and white water the flow
// carries. How far the water has fallen sets its air, the share of its surface that is white. More air makes more of it
// white rather than the white more solid, and it stays clear between. After kWhiteWater and kFallShape.
static const char* kRunningWater = R"(
uniform sampler2D uRunningWater; // PostFxRunningWater
uniform float uWhiteWater; // Of the air water has, how much shows

const float LEVEL = 128.0 / 255.0;
const float SLOPE_UNIT = 6.0; // Brings the texture's slopes to about 1 on average

struct Running {
    float white; // How white the water is here
    float body;  // ...and how thick the white water lies, for its shading
    vec2 slope;  // Of its ripples, about 1 on average, along the texture's x and y
};

// How white water with this much air is where its foam ranks `rank`. Foam finer than a pixel (blur 1) evens out.
float WhiteAt(float rank, float air, float blur) {
    const float SOFT = 0.27;
    float edge = mix(1.0 + SOFT, -SOFT, air);
    return mix(smoothstep(edge - SOFT, edge + SOFT, rank), air, blur);
}

// One layer of it. air: the share this layer turns white. lod: mip levels softer than the sharpest.
Running RunningLayer(vec2 uv, float air, float blur, float lod) {
    vec4 t = texture(uRunningWater, uv, lod);
    return Running(WhiteAt(t.r, air, blur), t.r, (t.gb - LEVEL) * SLOPE_UNIT);
}

// Of two layers over each other that turn `air` of the water white between them, the share each does
float AirOfEach(float air) {
    return 1.0 - sqrt(1.0 - clamp(air, 0.0, 1.0));
}

// White water in this light, which the ripples and the foam's own thickness shade
vec3 WhiteColor(vec3 light, float body) {
    return light * (0.6 + 0.4 * smoothstep(0.1, 1.0, body));
}
)";

// The share of the sun that reaches a wide, soft thing, for vertex shaders. Taken over all of it from the far shadow
// cascade, so shadows cross it softly.
static const char* kSunAround = R"(
uniform sampler2DShadow uShadowMap;
uniform mat4 uLightViewProj[2];
uniform float uShadowsValid;

float SunAround(vec3 center, float radius) {
    if (uShadowsValid < 0.5) {
        return 1.0;
    }
    const int TAPS = 8;
    float lit = 0.0;
    for (int i = 0; i < TAPS; i++) {
        float a = float(i) * 2.4;
        float r = radius * sqrt((float(i) + 0.5) / float(TAPS));
        vec4 lp = uLightViewProj[1] * vec4(center + vec3(cos(a), sin(a * 1.7) * 0.6, sin(a)) * r, 1.0);
        vec3 uvz = lp.xyz / lp.w * 0.5 + 0.5;
        bool outside = any(lessThan(uvz, vec3(0.0))) || any(greaterThan(uvz, vec3(1.0)));
        lit += outside ? 1.0 : textureLod(uShadowMap, vec3((uvz.x + 1.0) * 0.5, uvz.y, uvz.z - 0.001), 0.0);
    }
    return lit / float(TAPS);
}
)";

// The falls' sheets, rounded out from the rock behind them. Each instance is one of the game's triangles, split into
// uMeshSplit^2. After kSunAround and kFallShape.
static const char* kFallVs = R"(
layout(location = 0) in vec4 aCornerA; // World position and the distance fallen
layout(location = 1) in vec4 aCornerB;
layout(location = 2) in vec4 aCornerC;
layout(location = 3) in vec4 aLayA; // Distance across, its share, the fall's width and what is left to fall
layout(location = 4) in vec4 aLayB;
layout(location = 5) in vec4 aLayC;
layout(location = 6) in vec4 aOutA; // The way the sheet faces, half as long where that may be the other way around, and
layout(location = 7) in vec4 aOutB; // how much of it shows
layout(location = 8) in vec4 aOutC;
uniform mat4 uViewProj;
uniform vec3 uEye;
uniform int uMeshSplit;
uniform float uFountain;   // 1 for a fountain's water, which stands free and is round already
uniform float uSprayLayer; // 0 for the sheet itself, then each layer of spray around it, outward
out vec3 vWorld;
out vec4 vLay; // Distance fallen and across, share of the way across, distance left to fall
out vec3 vOut;
out float vWidth;
out float vShown;
out float vSun;
out float vLevel; // 1 at the lip, where the water still lies level, to 0 where it falls
flat out float vSpill; // 1 for water that spills over a low step, 0 for a tall fall
flat out vec3 vAcross; // The way along the sheet in which the distance across it grows

const float SPILL_OUT = 0.2;      // Of its height, how far out from its step a spill hangs
const float SPILL_ROUND = 0.35;   // ...and how far down it has rounded the edge
const float SPRAY_OUT = 16.0;     // World units each layer of spray hangs before the one within it
const float SPRAY_WIDE = 14.0;    // ...and how far past its sides it reaches
const float LIP_ROUND = 45.0;     // World units below the lip of a tall fall where it has turned to face outward
const float SUN_SPREAD = 60.0;    // World units shadows on it soften over

// The share each of the triangle's corners has in the mesh's vertex. Row n of the mesh holds n + 1 of them (FallMesh).
vec3 MeshCorner() {
    int row = int((sqrt(float(gl_VertexID * 8 + 1)) - 1.0) * 0.5 + 0.001);
    int at = gl_VertexID - row * (row + 1) / 2;
    return vec3(float(uMeshSplit - row), float(row - at), float(at)) / float(uMeshSplit);
}

// Falls straight down don't tell which side is out; theirs is the one the eye is on
vec3 Outward(vec3 facing, vec3 pos) {
    bool eitherWay = dot(facing, facing) < 0.6;
    return normalize(eitherWay && dot(facing, uEye - pos) < 0.0 ? -facing : facing);
}

// The way along the sheet in which the distance across it grows
vec3 AcrossSheet(vec3 facing) {
    vec3 across = normalize(cross(facing, vec3(0.0, 1.0, 0.0)) + vec3(1e-4));
    float grows = dot(across, aCornerB.xyz - aCornerA.xyz) * (aLayB.x - aLayA.x) +
                  dot(across, aCornerC.xyz - aCornerA.xyz) * (aLayC.x - aLayA.x);
    return grows < 0.0 ? -across : across;
}

void main() {
    vec3 w = MeshCorner();
    vec4 corner = aCornerA * w.x + aCornerB * w.y + aCornerC * w.z;
    vec4 lay = aLayA * w.x + aLayB * w.y + aLayC * w.z;
    vec4 facing = aOutA * w.x + aOutB * w.y + aOutC * w.z;
    vShown = facing.w;
    vOut = Outward(facing.xyz, corner.xyz);
    vLay = vec4(corner.w, lay.x, lay.y, lay.w);
    vWidth = lay.z;

    float side = lay.y * 2.0 - 1.0;
    vWorld = corner.xyz + vOut * RoundedOut(vWidth, side, corner.w) * (1.0 - uFountain);
    // A spill rounds the edge of its step and hangs just clear of it, or it would lie flat on the rock
    float drop = max(corner.w + lay.w, 1.0);
    vSpill = (1.0 - smoothstep(60.0, 160.0, drop)) * (1.0 - uFountain);
    float straight = 1.0 - clamp(corner.w / (drop * SPILL_ROUND), 0.0, 1.0);
    vWorld += vOut * vSpill * drop * SPILL_OUT * sqrt(1.0 - straight * straight);
    // It leaves the lip level with the water above and turns over it to face outward
    vLevel = max(1.0 - corner.w / min(drop * SPILL_ROUND, LIP_ROUND), 0.0);
    // ...and is lit as the water over the step is, clear of the shadow within the rock
    vSun = SunAround(vWorld + (vOut + vec3(0.0, 1.0, 0.0)) * SUN_SPREAD * 0.8 * vSpill, SUN_SPREAD);
    // Rounded, it turns toward its sides
    vec3 across = AcrossSheet(vOut);
    vAcross = across;
    // Spray hangs on whichever side is seen. Seen edge-on it draws in to the sheet.
    float toEye = clamp(dot(vOut, normalize(uEye - vWorld)) * 3.0, -1.0, 1.0);
    vWorld += (vOut * SPRAY_OUT * toEye + across * side * SPRAY_WIDE) * uSprayLayer * smoothstep(60.0, 420.0, corner.w);
    vOut = normalize(vOut + across * side * 0.5);
    vec4 clip = uViewProj * vec4(vWorld, 1.0);
    // Into the share of the depth range the game's own shader draws into
    gl_Position = vec4(clip.xy, clip.z * DEPTH_SCALE, clip.w);
}
)";

// Falling water speeds up, so what it carries is laid out by how long the water has fallen: ripples and foam that are
// round in the pool above stretch into strands as the water gains speed. Two layers run past each other at paces of
// their own. A thin sheet has almost no color: it shows what stands behind it, bent by the ripples. After kRunningWater
// and kWaterOptics.
static const char* kFallFs = R"(
in vec3 vWorld;
in vec4 vLay;
in vec3 vOut;
in float vWidth;
in float vShown;
in float vSun;
in float vLevel;
flat in float vSpill;
flat in vec3 vAcross;

uniform sampler2D uSceneColor; // What the game drew behind it
uniform sampler2D uOpaqueDepth;
uniform float uClarity;
uniform float uFallTime; // Seconds the falls have run, at Fall Speed; running back where water rises
uniform float uFountain; // As kFallVs has it
uniform float uStirred;  // The share of the water a fountain's nozzle has whitened before it falls
uniform float uFogOn;
uniform float uSprayLayer;  // 0 for the sheet itself, then each layer of spray around it, outward
uniform float uSprayAmount; // How thick the spray is, from Fall Mist

layout(location = 0) out vec4 fragColor;
#ifdef FRONT_DEPTH_OUT
// r = the view depth the fog and depth of field measure to: the sheet's own where it hides all that is behind it, nearer
// to what is behind the more of that shows; g = the share of what is behind it that shows
layout(location = FRONT_DEPTH_OUT) out vec4 outFrontDepth;
#endif

const float FALL_START = 160.0;    // World units a second at the lip
const float FALL_GRAVITY = 420.0;  // World units per second squared
const float TILE_WIDTH = 150.0;    // World units the texture spans across the fall
const float TILE_SECONDS = 2.4;    // ...and how long water takes to fall through it
const vec3 NEAR_LAYER = vec3(1.9, 1.45, 1.2); // How much smaller the second layer is each way, and how much faster
const float WANDER = 0.03;         // Of the texture's width, how far strands stray on their way down
const float STAGGER = 2.2;         // Of the texture's length, how far apart in time neighboring strands may be
const float STAGGER_WIDTH = 830.0; // World units across before that repeats
const float LIP_AIR = 0.26;        // The share that is white however short the fall
const float LANDING_AIR = 0.35;    // Of the water still clear, how much turns white as it lands
const float LANDING_SHARE = 0.16;  // ...over this much of the fall
const float THICKNESS = 9.0;       // World units of water in the sheet, which color it as they would a pool
const float FOUNTAIN_THICKNESS = 2.0; // ...and in each side of a fountain
const float SHEET_GLOW = 0.3;      // Of the light on it, what the clear water scatters back
const float RIPPLES = 0.3;         // How steep the ripples are
const float REFRACT_PIXELS = 8.0;  // How far an average ripple bends what stands behind
const float MIRROR_REACH = 700.0;  // World units off that what it mirrors on the screen is taken to be
const float STEADY = 0.2;          // Of the ripples, how much bends the scene the water mirrors
const float WHITE_SHEEN = 0.3;     // Of what the clear water mirrors, how much white water does
const float VEIL = 0.6;            // How much fine spray fills in between the strands where the water is all air
const float SPRAY_OPACITY = 0.45;  // Of a layer of spray at its thickest
const float SPRAY_TILE = 420.0;    // World units its texture spans across the fall
const float SPRAY_SECONDS = 1.9;   // ...and how long it takes to drift down through it, slower than the water
const float FARTHEST_BEHIND = 12.0; // Times the sheet's distance, how far what is behind it counts as at most
const float BARELY_THERE = 0.15;    // ...where it hides more than this, farther the less it hides
const float SOFT_DEPTH = 10.0;     // World units before what lies behind it over which the sheet fades out
const float LOCAL_LIGHT = 0.7;

float FallSpeed(float along) {
    return sqrt(FALL_START * FALL_START + 2.0 * FALL_GRAVITY * max(along, 0.0));
}

// Seconds the water has taken to fall this far
float FallTime(float along) {
    return (FallSpeed(along) - FALL_START) / FALL_GRAVITY;
}

// The water at a place on the sheet. Its slope is along the sheet's own way across and down.
Running SheetAt(float along, float across, float air) {
    vec2 uv = vec2(across / TILE_WIDTH, FallTime(along) / TILE_SECONDS);
    float run = uFallTime / TILE_SECONDS;
    uv.x += (textureLod(uRunningWater, uv * vec2(0.5, 0.4) - vec2(0.0, fract(run * 0.4)), 5.0).a - 0.5) * WANDER;
    // Neighboring strands left the lip at different times, or a wide fall would show the texture repeat in rows
    uv.y += (textureLod(uRunningWater, vec2(across / STAGGER_WIDTH, 0.37), 4.0).a - 0.5) * STAGGER;
    float blur = smoothstep(1.5, 7.0, length(vec2(dFdx(across), dFdy(across))));
    float each = AirOfEach(air);
    Running far = RunningLayer(uv - vec2(0.0, fract(run)), each, blur, 0.0);
    Running near = RunningLayer(uv * NEAR_LAYER.xy + vec2(0.37, 0.61 - fract(run * NEAR_LAYER.y * NEAR_LAYER.z)), each,
                                blur, 0.0);
    // Stretched along the fall, the ripples are as much less steep that way
    float stretch = max(FallSpeed(along) * TILE_SECONDS / TILE_WIDTH, 1.0);
    vec2 slope = (far.slope + near.slope) * 0.7 / vec2(1.0, stretch);
    return Running(1.0 - (1.0 - far.white) * (1.0 - near.white), max(far.body * far.white, near.body * near.white), slope);
}

// The light on the water: white water scatters so much that it is lit from every side, and glows with the sun behind it
vec3 FallLight(vec3 n, vec3 dir) {
    vec3 light = uAmbientColor * AMBIENT_SCATTER;
    if (uHasSun > 0.5) {
        float facing = 0.35 + 0.65 * clamp(dot(n, uLightDir) * 0.6 + 0.4, 0.0, 1.0);
        float through = 0.35 * pow(max(dot(dir, uLightDir), 0.0), 4.0);
        light += uLightColor * (facing + through) * vSun;
    }
    light *= DarknessKept();
    for (int i = 0; i < uPointCount; i++) {
        vec3 d = vWorld - uPointPos[i];
        light += uPointColor[i] * max(PointFalloff(i, dot(d, d)), 0.0) * LOCAL_LIGHT * uPointStrength;
    }
    return OnWhiteWater(light);
}

float SceneDistance(vec2 pix) {
    ivec2 q = ClampPixel(ivec2(pix));
    return RayThrough(vec2(q) + 0.5, texelFetch(uOpaqueDepth, q, 0).r).dist;
}

// What stands behind the sheet, bent by its slopes, less so toward its sides, past which nothing is bent
vec3 SeenThrough(vec2 slope, float dist, float inside) {
    vec2 across = vec2(dFdx(vLay.y), dFdy(vLay.y));
    vec2 down = vec2(dFdx(vLay.x), dFdy(vLay.x));
    vec2 bend = across / max(length(across), 1e-5) * slope.x + down / max(length(down), 1e-5) * slope.y;
    // Ripples farther off look smaller, and so does what they do
    float pixels = min(REFRACT_PIXELS, 6.0 / max(length(across), 1e-3)) * inside;
    vec2 pix = gl_FragCoord.xy + bend * pixels;
    // What stands in front of the water can't show through it
    pix = SceneDistance(pix) < dist ? gl_FragCoord.xy : pix;
    return textureLod(uSceneColor, pix / vec2(textureSize(uSceneColor, 0)), 0.0).rgb;
}

// What the water mirrors along r: the scene where it is on the screen, else the sky above and dim surroundings below.
// The scene is looked up along the calmer `steady`, or neighboring pixels would mirror unrelated parts of it.
vec3 Mirrored(vec3 r, vec3 steady) {
    vec3 around = mix(Surroundings(), SkyColor(r), smoothstep(-0.6, 0.2, r.y));
    vec4 sp = Project(vWorld + steady * MIRROR_REACH);
    vec2 uv = (sp.xy - uViewport.xy) / uViewport.zw;
    vec2 inside = smoothstep(vec2(0.0), vec2(0.15), uv) * smoothstep(vec2(0.0), vec2(0.15), 1.0 - uv);
    float shown = sp.w > 0.0 ? inside.x * inside.y : 0.0;
    return shown > 0.0 ? mix(around, texelFetch(uSceneColor, ClampPixel(ivec2(sp.xy)), 0).rgb, shown) : around;
}

// The highlights of the sun and the local lights
vec3 Glints(vec3 dir, vec3 n, float fresnel) {
    vec3 glints = SunGlint(dir, n, fresnel, vSun) + SunSparkle(dir, n, vSun);
    for (int i = 0; i < uPointCount; i++) {
        vec3 d = uPointPos[i] - vWorld;
        float spec = pow(max(dot(n, normalize(normalize(d) - dir)), 0.0), 40.0);
        glints += uPointColor[i] * max(PointFalloff(i, dot(d, d)), 0.0) * spec * uPointStrength;
    }
    return glints * DarknessKept();
}

// The share of the water here that is white: more the farther it has fallen, and more again as it lands
float FallAir() {
    float drop = vLay.x + vLay.w;
    float landing = 1.0 - smoothstep(0.0, max(drop * LANDING_SHARE, 1.0), vLay.w);
    float air = LIP_AIR * smoothstep(0.0, 14.0, vLay.x) + (1.0 - LIP_AIR) * AirAfter(vLay.x);
    air += (1.0 - air) * landing * LANDING_AIR * AirAfter(drop * 4.0);
    return clamp(mix(air, 1.0, uStirred) * uWhiteWater, 0.0, 1.0);
}

// Turned to be seen from along dir, as both sides of a fountain are
vec3 TowardEye(vec3 n, vec3 dir) {
    const float GRAZING = 0.15;
    n = dot(n, dir) > 0.0 ? -n : n;
    return normalize(n - dir * max(dot(n, dir) + GRAZING, 0.0));
}

void WriteFall(vec3 color, float alpha, float hides, float dist) {
    fragColor = vec4(color, alpha);
#ifdef FRONT_DEPTH_OUT
    float hidden = alpha * hides;
    float farthest = FARTHEST_BEHIND / max(smoothstep(0.0, BARELY_THERE, hidden), 1e-4);
    float behind = clamp(SceneDistance(gl_FragCoord.xy) / dist, 1.0, farthest);
    outFrontDepth = vec4(min(pow(behind, 1.0 - hidden) / gl_FragCoord.w, 65504.0), 1.0 - hidden, 0.0, 1.0);
#endif
}

// Soft, uneven clouds of spray the falling water drags along, 0 to 1. Each layer has its own.
float SprayClouds(float layer) {
    vec2 uv = vec2(vLay.y / SPRAY_TILE, FallTime(vLay.x) / SPRAY_SECONDS);
    float run = uFallTime / SPRAY_SECONDS;
    vec2 at = vec2(0.31, 0.47) * layer;
    float broad = textureLod(uRunningWater, uv * vec2(0.8, 0.5) + at - vec2(0.0, fract(run * 0.5)), 5.5).r;
    float fine = textureLod(uRunningWater, uv * vec2(1.9, 1.0) + at.yx - vec2(0.0, fract(run)), 4.7).r;
    return smoothstep(0.32, 0.68, broad * 0.55 + fine * 0.45);
}

// How far in from the nearer side of the fall this is, in world units
float FromSide() {
    return min(vLay.z, 1.0 - vLay.z) * vWidth;
}

// Fades what bends away from the view, where its outline would show
float Facing(vec3 dir) {
    return smoothstep(0.05, 0.45, abs(dot(vOut, dir)));
}

// A layer of spray around the sheet, where the water has turned white. Its ragged, soft sides hide the sheet's own.
void DrawSpray(float air, float dist, vec3 dir, float soft) {
    float clouds = SprayClouds(uSprayLayer);
    float reach = min(vWidth * 0.3, 70.0);
    float side = smoothstep(0.0, 1.0, (FromSide() - (1.0 - clouds) * reach * 0.5) / reach);
    float alpha = clouds * side * smoothstep(0.2, 0.75, air) * SPRAY_OPACITY * min(uSprayAmount, 1.6);
    vec3 color = FallLight(vOut, dir) * 0.92;
    color = uFogOn > 0.5 ? mix(color, uFogColor, FogFactor(vWorld)) : color;
    WriteFall(color, alpha * vShown * soft * Facing(dir), 1.0, dist);
}

void main() {
    float air = FallAir();
    if (uSprayLayer > 0.5) {
        float away = length(vWorld - uEye);
        float before = clamp((SceneDistance(gl_FragCoord.xy) - away) / (SOFT_DEPTH * 3.0), 0.0, 1.0);
        DrawSpray(air, away, (vWorld - uEye) / away, before * smoothstep(20.0, 120.0, away));
        return;
    }
    Running water = SheetAt(vLay.x, vLay.y, air);

    vec3 toSurface = vWorld - uEye;
    float dist = length(toSurface);
    vec3 dir = toSurface / dist;
    vec3 facing = normalize(mix(vOut, vec3(0.0, 1.0, 0.0), vLevel));
    vec3 slope = vec3(0.0, water.slope.y, 0.0) - vAcross * water.slope.x;
    vec3 n = normalize(facing + slope * RIPPLES);
    vec3 steady = normalize(facing + slope * RIPPLES * STEADY);
    if (uFountain > 0.5) {
        n = TowardEye(n, dir);
        steady = TowardEye(steady, dir);
    }
    vec3 light = FallLight(n, dir);

    // Strands of it come loose at the sides, more of them the farther it has fallen
    float inside = smoothstep(0.0, mix(8.0, 60.0, air), FromSide() - (1.0 - water.body) * mix(4.0, 40.0, air));
    // Between them fine spray fills in as the water turns to air, so tall falls run together instead of standing in lines
    float veil = air * air * VEIL * (0.5 + 0.5 * SprayClouds(0.0));
    float white = 1.0 - (1.0 - water.white) * (1.0 - veil);

    float cover = WaterOpacity(mix(THICKNESS, FOUNTAIN_THICKNESS, uFountain) * (1.0 + 2.0 * air), uClarity);
    // A fountain's sides and jet show through each other, which are not in the scene behind them, so it blends instead
    vec3 behind = uFountain > 0.5 ? vec3(0.0) : SeenThrough(water.slope, dist, inside);
    vec3 color = mix(behind, light * SHEET_GLOW, cover);
    color = mix(color, WhiteColor(light, mix(water.body, 0.5, veil)), white);

    float fresnel = WaterFresnel(dir, n);
    float wet = mix(1.0, WHITE_SHEEN, white);
    float mirror = clamp(uReflectivity * fresnel, 0.0, 1.0) * wet;
    color = mix(color, Mirrored(reflect(dir, n), reflect(dir, steady)), mirror) + Glints(dir, n, fresnel) * wet;
    // The share of what stands behind that it hides, which is fogged already
    float solid = uFountain > 0.5 ? 1.0 - (1.0 - cover) * (1.0 - white) * (1.0 - mirror)
                                  : max(white, max(cover, mirror));
    if (uFogOn > 0.5) {
        float fog = FogFactor(vWorld);
        color = uFountain > 0.5 ? mix(color, uFogColor * solid, fog) : mix(color, uFogColor, fog * solid);
    }
    float soft = clamp((SceneDistance(gl_FragCoord.xy) - dist) / SOFT_DEPTH, 0.0, 1.0);
    float shown = inside * vShown * max(soft * Facing(dir), vSpill);
    if (uFountain > 0.5) {
        WriteFall(color / max(solid, 0.02), shown * solid, 1.0, dist);
        return;
    }
    WriteFall(color, shown, solid, dist);
}
)";

// How damp a waterfall's spray keeps what lies around it: soaked beside where it lands, drying with distance and
// height, and wet up the rock it runs down. Read by what decides how wet
// surfaces are (kSurfaceWetness). MAX_IMPACTS (kPostFxMaxFallImpacts) is defined
// for every shader.
static const char* kFallDamp = R"(
uniform int uFallCount;
uniform vec4 uFallLine[MAX_IMPACTS];   // Where each lands: x and z of both ends
uniform vec4 uFallOut[MAX_IMPACTS];    // x and z of the way it falls outward, how far it does, the height it lands at
uniform vec2 uFallSpray[MAX_IMPACTS];  // World units it falls, and how far its spray reaches

const float SPRAY_CORE = 0.3;     // Of the spray's reach, how far everything is soaked
const float SPRAY_BEHIND = 1.8;   // Behind the fall the spray reaches this many times less far
const float SPRAY_HEIGHT = 0.8;   // Heights count this much of a distance across the ground
const float ROCK_BESIDE = 90.0;   // World units beside the fall over which the rock it runs down dries
const float ROCK_BEHIND = 90.0;   // ...and how far behind it that rock may lie
const float FALL_FILM = 0.7;      // How much water stands on level ground where the spray is thickest

struct FallSpray {
    float damp; // How wet it keeps a surface
    float film; // ...and how much water stands on one that lies level
};

// What one fall's spray does at pos, uneven by ragged, -1 to 1
FallSpray FallSprayOf(int i, vec3 pos, float ragged) {
    vec4 fall = uFallOut[i];
    vec2 size = uFallSpray[i]; // How far it falls, and how far its spray reaches
    vec2 a = uFallLine[i].xy;
    vec2 ab = uFallLine[i].zw - a;
    float len = max(length(ab), 1e-3);
    float along = dot(pos.xz - a, ab) / len;
    vec2 away = pos.xz - a - ab * clamp(along / len, 0.0, 1.0);
    float outward = dot(away, fall.xy);
    float height = pos.y - fall.w;

    float across = length(away) * mix(1.0, SPRAY_BEHIND, smoothstep(0.0, -0.8, outward / max(length(away), 1.0)));
    float reached = length(vec2(across, height * SPRAY_HEIGHT)) / size.y;
    float mist = 1.0 - smoothstep(SPRAY_CORE, 1.0, reached + ragged * 0.22);

    // The rock from the fall's face back to its lip, up its whole height
    float beside = max(max(-along, along - len), 0.0);
    float rock = (1.0 - smoothstep(0.2, 1.0, beside / ROCK_BESIDE + ragged * 0.35)) *
                 smoothstep(-ROCK_BEHIND - fall.z * 1.6, -fall.z * 1.6, outward) *
                 (1.0 - smoothstep(30.0, 90.0, outward)) * smoothstep(-60.0, 0.0, height) *
                 (1.0 - smoothstep(0.0, 40.0, height - size.x));
    // None stands behind the fall, which is drawn before the film's reflections are laid over the view
    return FallSpray(max(mist, rock), smoothstep(0.7, 1.0, mist) * (1.0 - rock) * FALL_FILM);
}

// Whether a fall's spray, or the rock it runs down, might reach pos
bool NearFall(vec3 pos) {
    for (int i = 0; i < uFallCount; i++) {
        vec2 toMiddle = pos.xz - (uFallLine[i].xy + uFallLine[i].zw) * 0.5;
        float halfWidth = length(uFallLine[i].zw - uFallLine[i].xy) * 0.5;
        float reach = halfWidth + max(uFallSpray[i].y * 1.25, uFallOut[i].z * 1.6 + ROCK_BEHIND + ROCK_BESIDE * 1.4);
        if (dot(toMiddle, toMiddle) < reach * reach) {
            return true;
        }
    }
    return false;
}

FallSpray FallSprayAt(vec3 pos) {
    FallSpray spray = FallSpray(0.0, 0.0);
    if (!NearFall(pos)) {
        return spray;
    }
    // Broad patches, and streaks where water runs down walls
    float ragged = ValueNoise(pos.xz / 55.0 + pos.y / 90.0) +
                   ValueNoise(vec2(pos.x + pos.z * 0.8, pos.y * 0.12) / 17.0) - 1.0;
    for (int i = 0; i < uFallCount; i++) {
        FallSpray one = FallSprayOf(i, pos, ragged);
        spray.damp = max(spray.damp, one.damp);
        spray.film = max(spray.film, one.film);
    }
    return spray;
}
)";

// What falls do to the water they land in and run out of: where they land, rings run outward and carry white water with
// them, which breaks up as it goes. Read by the water's surface (kWaterFs) with CHURN defined, after kRunningWater.
static const char* kChurnFs = R"(
uniform int uImpactCount;
uniform vec4 uImpactLine[MAX_IMPACTS];  // x and z of both ends
uniform vec4 uImpactShape[MAX_IMPACTS]; // x and z of the way it falls outward, how far it churns (negative for the lip of
                                        // a fall below), its water's height
uniform float uFallHeight[MAX_IMPACTS]; // World units each falls
uniform float uChurnTime;
uniform float uFallStrength; // Weaker falls stir the water less, while rapids run as they do
uniform float uRapids; // 1 for water drawn with a waterfall's texture, which runs away from the falls all along

const float LIP_SPEED = 80.0;     // World units a second water runs over the lip of a fall
const float LIP_CLEAR = 0.85;     // How much of the water's color is gone at the lip, where it runs thin
const float RAPIDS_SPEED = 45.0;  // World units a second rapids run
const float RAPIDS_AIR = 0.07;    // The share of rapids that is white far from any fall
const float FLOW_PERIOD = 2.2;    // Seconds the flow carries its water along before it starts over, fading to another
const float POOL_TILE = 210.0;    // World units the running water's texture spans, wider than across a fall
const float FLOW_RIPPLES = 0.07;  // How steep the ripples the flow carries are
const float RING_STEEP = 0.17;    // How steep the rings are where a tall fall lands
const float RING_REACH = 2.2;     // How far they run, of how far the fall churns (kRingReach)
const float WHITE_MIRROR = 0.4;   // Of what clear water mirrors, how much white water does

struct Churn {
    float air;  // The share of the water that is white
    vec2 flow;  // World units a second
    vec2 rings; // The slope of the rings running out from where falls land
    float lip;  // 1 where the water runs over the edge
    float moved; // How much of all this there is, 0 for calm water
};

// The rings at d world units from where water that fell `drop` lands: a few lengths of them, running outward
float RingSlope(float d, float drop, float bend, float footprint) {
    float longest = mix(24.0, 70.0, clamp(drop / 500.0, 0.0, 1.0));
    float slope = 0.0;
    float share = 0.5;
    for (int i = 0; i < 3; i++) {
        float k = 6.2832 / longest;
        float shown = 1.0 - smoothstep(longest * 0.2, longest * 0.45, footprint);
        slope += cos(d * k - uChurnTime * sqrt(k) * 11.0 + bend * float(i + 2)) * share * shown;
        longest *= 0.61;
        share *= 0.66;
    }
    return slope;
}

// Where the water runs over the edge above a fall, d world units off
void AddLip(inout Churn c, vec4 shape, float d) {
    float near = clamp(1.0 + d / shape.z, 0.0, 1.0);
    c.flow += shape.xy * near * LIP_SPEED;
    c.lip = max(c.lip, near * near * uFallStrength);
    c.moved = max(c.moved, near * uFallStrength);
}

// Where a fall lands: dir points here from there, over d world units. Returns how strong its rings are here, for
// ChurnAt to even out where several overlap.
float AddLanding(inout Churn c, vec4 shape, float height, vec2 dir, float d, float bend, float uneven, float footprint) {
    float near = clamp(1.0 - d / shape.z, 0.0, 1.0);
    float ringed = clamp(1.0 - d / (shape.z * RING_REACH), 0.0, 1.0);
    // Close by it starts slow, or carrying it this far apart would swirl it around the fall's ends
    c.flow += dir * min(near * (35.0 + 90.0 * AirAfter(height)), d * 0.6 / FLOW_PERIOD);
    // Twice what the water had on its way down, as landing breaks it up
    c.air = max(c.air, AirAfter(height * 2.0) * near * near * (0.6 + 0.8 * uneven));
    c.moved = max(c.moved, ringed * uFallStrength);
    float ring = ringed * ringed * (0.6 + 0.4 * AirAfter(height)) * (0.4 + 1.2 * uneven);
    c.rings += dir * RingSlope(d, height, bend, footprint) * ring;
    return ring;
}

Churn ChurnAt(vec2 xz, float footprint) {
    Churn c = Churn(uRapids * RAPIDS_AIR, vec2(0.0), vec2(0.0), 0.0, uRapids);
    float nearest = 1e6;
    vec2 fromNearest = vec2(0.6, 0.8);
    float bend = (textureLod(uRunningWater, xz / 700.0, 3.0).a - 0.5) * 7.0;
    float uneven = textureLod(uRunningWater, xz / 380.0 + uChurnTime * vec2(0.013, -0.009), 3.0).a;
    float ringSum = 0.0, ringMost = 1e-3;
    for (int i = 0; i < uImpactCount; i++) {
        vec4 shape = uImpactShape[i];
        if (abs(shape.w - vWorld.y) > 2.0) {
            continue;
        }
        vec2 a = uImpactLine[i].xy;
        vec2 ab = uImpactLine[i].zw - a;
        vec2 away = xz - a - ab * clamp(dot(xz - a, ab) / max(dot(ab, ab), 1e-3), 0.0, 1.0);
        float d = length(away);
        vec2 dir = d > 1e-3 ? away / d : vec2(0.0);
        if (shape.z < 0.0) {
            AddLip(c, shape, d);
            continue;
        }
        if (d < nearest) {
            nearest = d;
            fromNearest = dir;
        }
        float ring = AddLanding(c, shape, uFallHeight[i], dir, d, bend, uneven, footprint);
        ringSum += ring;
        ringMost = max(ringMost, ring);
    }
    // A fall that lands along a bent line has an impact for each stretch of it, whose rings are one fall's
    c.rings *= RING_STEEP * uFallStrength * ringMost / max(ringSum, ringMost);
    c.flow += fromNearest * min(uRapids * RAPIDS_SPEED, nearest * 0.2);
    // The last of it dissolves rather than dotting the calm water
    c.air = clamp(c.air * smoothstep(0.0, 0.12, c.air) * uWhiteWater, 0.0, 1.0);
    return c;
}

// The water the flow carries, in two phases that each start over while the other shows
Running PoolWater(vec2 xz, Churn c, float footprint) {
    float phase = fract(uChurnTime / FLOW_PERIOD);
    float other = fract(phase + 0.5);
    float share = abs(phase * 2.0 - 1.0); // Of the other phase
    float blur = smoothstep(1.5, 7.0, footprint);
    vec4 a = texture(uRunningWater, (xz - c.flow * (phase - 0.5) * FLOW_PERIOD) / POOL_TILE);
    vec4 b = texture(uRunningWater, (xz - c.flow * (other - 0.5) * FLOW_PERIOD) / POOL_TILE + vec2(0.43, 0.71));
    // Blending the two evens their ranks out toward the middle, which this spreads out again
    float spread = 1.0 / sqrt(share * share + (1.0 - share) * (1.0 - share));
    vec4 t = (mix(a, b, share) - vec4(0.5, LEVEL, LEVEL, 0.5)) * spread + vec4(0.5, LEVEL, LEVEL, 0.5);
    return Running(WhiteAt(t.r, c.air, blur), clamp(t.r, 0.0, 1.0), (t.gb - LEVEL) * SLOPE_UNIT);
}

// The share of the sun that reaches it: light spreads through white water, which softens the edges of the shadows on it
// over `spread` world units
float SoftSun(sampler2DShadow shadowMap, vec3 pos, float spread, int taps, float noise) {
    if (uHasSun < 0.5 || uShadowsValid < 0.5) {
        return 1.0;
    }
    float lit = 0.0;
    for (int i = 0; i < taps; i++) {
        float angle = float(i) * 2.4;
        float far = sqrt((float(i) + 0.5) / float(taps)) * spread;
        vec3 offset = vec3(cos(angle), sin(angle * 1.7) * 0.7, sin(angle)) * far;
        lit += SampleShadow(shadowMap, pos + offset, vec3(0.0, 1.0, 0.0), noise);
    }
    return lit / float(taps);
}

// White water over the water's color
vec3 AddWhite(vec3 color, Running water, vec3 n, float sunVis) {
    vec3 light = uAmbientColor * AMBIENT_SCATTER;
    if (uHasSun > 0.5) {
        light += uLightColor * clamp(dot(n, uLightDir) * 0.75 + 0.25, 0.0, 1.0) * sunVis;
    }
    return mix(color, WhiteColor(OnWhiteWater(light * DarknessKept()), water.body), water.white);
}
)";

// Mist where the falls land: soft puffs that rise from the line where the water lands, spread outward, thin out and
// start over. PUFFS a fall is defined by the backend, which draws an instance a puff. After kFallShape.
static const char* kFallMistVs = R"(
uniform vec4 uImpactLine[MAX_IMPACTS];
uniform vec4 uImpactShape[MAX_IMPACTS]; // As kChurnFs has it
uniform float uPuffSize[MAX_IMPACTS]; // World units across half of each one's puffs as they form
uniform float uImpactShare[MAX_IMPACTS]; // How much of its mist shows
uniform float uFallHeight[MAX_IMPACTS]; // World units each falls
uniform float uFallLean[MAX_IMPACTS];   // ...and moves outward on the way, negative where it lands all around its point
uniform float uChurnTime;
uniform vec2 uMistWind; // World units a second the wind carries it, along x and z
out vec2 vCorner;
out vec3 vWorld;
out float vFade;
out float vRadius;
out float vSeed;
flat out vec3 vLight; // On the whole puff
flat out float vChurn; // 0 for mist, 1 for the spray that boils where the water lands

float Rand(float n) {
    return fract(sin(n * 12.9898) * 43758.5453);
}

struct Puff {
    vec3 center;
    float radius;
    float shown;
};

// Born in the plunge, thrown outward and up, slowing as the air holds it back
Puff PlungePuff(vec4 line, vec4 shape, float size, float seed, float age, float life) {
    vec2 away = shape.xy;
    float spread = 1.0 - (1.0 - age) * (1.0 - age);
    vec2 side = vec2(-away.y, away.x) + (dot(away, away) < 0.5 ? vec2(cos(seed), sin(seed)) : vec2(0.0));
    vec2 xz = mix(line.xy, line.zw, Rand(seed));
    xz += (away * (0.2 + 3.2 * Rand(seed + 1.0)) + side * (Rand(seed + 2.0) - 0.5) * 2.2) * size * spread;
    xz += uMistWind * age * life;
    float y = shape.w + size * (0.25 + spread * (0.3 + 2.6 * Rand(seed + 3.0) * Rand(seed + 4.0)));
    float radius = size * (0.55 + 1.1 * age) * (0.7 + 0.6 * Rand(seed + 6.0));
    return Puff(vec3(xz.x, y, xz.y), radius, 1.0);
}

// Torn off the falling water down its whole length: close to it and small where the water starts to whiten, farther out
// and larger the lower it is. It falls along at first, then hangs.
Puff SidePuff(vec4 line, vec4 shape, float height, float lean, float size, float seed, float age, float life) {
    float across = Rand(seed);
    // More of it off the sides than off the middle
    across = mix(across, smoothstep(0.0, 1.0, across), -0.6);
    float fallen = 0.12 + 0.8 * Rand(seed + 3.0);
    float whitened = AirAfter(fallen * height);
    fallen = min(fallen + (1.0 - (1.0 - age) * (1.0 - age)) * 0.12, 0.98);
    float width = length(line.zw - line.xy);
    float side = across * 2.0 - 1.0;
    // On the sheet, which leans out on its way down and is rounded
    float outward = RoundedOut(width, side, fallen * height) - lean * (1.0 - fallen) + size * (0.1 + 0.5 * age * Rand(seed + 1.0)) * fallen;
    vec2 along = (line.zw - line.xy) / max(width, 1e-3);
    vec2 xz = mix(line.xy, line.zw, across) + shape.xy * outward;
    xz += along * side * size * 0.35 * age * fallen + uMistWind * age * life * 0.35;
    float radius = size * mix(0.3, 0.75, fallen) * (0.75 + 0.5 * age) * (0.7 + 0.6 * Rand(seed + 6.0));
    return Puff(vec3(xz.x, shape.w + height * (1.0 - fallen), xz.y), radius, 0.8 * whitened);
}

// Low and dense along the whole line where the water lands, and gone so soon that it boils instead of bursting
Puff LandingPuff(vec4 line, vec4 shape, float size, float seed, float age) {
    float radius = min(size * 0.4, 42.0) * (0.7 + 0.6 * Rand(seed + 6.0));
    vec2 xz = mix(line.xy, line.zw, Rand(seed)) + shape.xy * radius * (0.2 + 1.3 * Rand(seed + 1.0));
    float rise = radius * (0.1 + 0.9 * Rand(seed + 3.0)) * 4.0 * age * (1.0 - age);
    return Puff(vec3(xz.x, shape.w + radius * 0.15 + rise, xz.y), radius * (0.75 + 0.5 * age), 1.8);
}

void main() {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    int fall = gl_InstanceID / ALL_PUFFS;
    int kind = gl_InstanceID % ALL_PUFFS;
    bool landing = kind >= PUFFS + SIDE_PUFFS;
    bool atSide = kind >= PUFFS && !landing;
    float id = float(gl_InstanceID);
    vec4 line = uImpactLine[fall];
    vec4 shape = uImpactShape[fall];
    float size = uPuffSize[fall];
    float lean = uFallLean[fall];
    float life = (2.4 + 2.0 * Rand(id + 0.3)) * (atSide ? 0.7 : 0.6 + size / 170.0);
    life = landing ? 0.3 + 0.25 * Rand(id + 0.3) : life;
    float cycle = uChurnTime / life + Rand(id + 5.7);
    float age = fract(cycle);
    float seed = id * 7.31 + mod(floor(cycle), 97.0) * 3.17;

    if (lean < 0.0) {
        // Each puff comes from a place of its own on the ring
        float angle = 6.2832 * Rand(seed + 7.0);
        shape.xy = vec2(cos(angle), sin(angle));
        lean = -lean;
        line += shape.xyxy * lean;
    }
    Puff puff = landing  ? LandingPuff(line, shape, size, seed, age)
                : atSide ? SidePuff(line, shape, uFallHeight[fall], lean, size, seed, age, life)
                         : PlungePuff(line, shape, size, seed, age, life);
    vChurn = landing ? 1.0 : 0.0;
    vec3 center = puff.center;
    vRadius = puff.radius;
    vec3 toPuff = center - uEye;
    float dist = length(toPuff);
    // Thins out as it spreads, and before the eye passes through it
    vFade = smoothstep(0.0, 0.3, age) * (1.0 - age) * uImpactShare[fall] * puff.shown *
            smoothstep(vRadius * 0.4, vRadius * 2.0, dist);
    if (vFade <= 0.004) {
        return;
    }
    vec3 dir = toPuff / max(dist, 1e-3);
    vec3 right = normalize(cross(dir, abs(dir.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    vec3 up = cross(right, dir);
    vCorner = vec2((gl_VertexID & 1) != 0 ? 1.0 : -1.0, (gl_VertexID & 2) != 0 ? 1.0 : -1.0);
    vSeed = mod(seed, 61.0);
    // The spray glows with the lit water around it, so a shadow doesn't pick out single puffs
    float sun = landing ? 0.35 + 0.65 * SunAround(center, size * 1.6) : SunAround(center, vRadius);
    vLight = AirborneLight(center, dir, sun);
    vWorld = center + (right * vCorner.x + up * vCorner.y) * vRadius;
    vec4 clip = uViewProj * vec4(vWorld, 1.0);
    gl_Position = vec4(clip.xy, 0.0, clip.w);
}
)";

// The light on mist and spray, for vertex shaders: a puff is lit as one. After kWhiteWater.
static const char* kAirborneLight = R"(
uniform float uFogOn;

// sun: the share of it that reaches the water at pos, which the view meets along dir
vec3 AirborneLight(vec3 pos, vec3 dir, float sun) {
    vec3 light = mix(uAmbientColor * AMBIENT_SCATTER, uFogColor, 0.2);
    if (uHasSun > 0.5 && uLightDir.y > 0.0) {
        light += uLightColor * sun * (0.55 + 0.2 * Phase(0.5, dot(dir, uLightDir)));
    }
    light *= DarknessKept();
    for (int i = 0; i < uPointCount; i++) {
        vec3 d = pos - uPointPos[i];
        light += uPointColor[i] * max(PointFalloff(i, dot(d, d)), 0.0) * 0.5 * uPointStrength;
    }
    light = OnWhiteWater(light);
    return uFogOn > 0.5 ? mix(light, uFogColor, FogFactor(pos)) : light;
}
)";

// After kFallShape
static const char* kFallMistFs = R"(
in vec2 vCorner;
in vec3 vWorld;
in float vFade;
in float vRadius;
in float vSeed;
flat in vec3 vLight;
flat in float vChurn;
uniform sampler2D uSceneDepth;
uniform sampler2D uFrontDepth;
uniform sampler2D uFogTex; // The haze, mist and ground cover the world is seen through, at this resolution too
uniform float uAirOn;
uniform float uChurnTime;

out vec4 fragColor;

const float MIST_OPACITY = 0.6; // Of a puff's middle, at its thickest
const float AIR_REACH = 10000.0; // The air is no thicker toward what lies farther than this

// A puff seen through the air before it. The mist is laid over a world that has all of its air already, so it takes the
// share that lies before it, as if the air were even along the way.
vec3 ThroughAir(vec3 light, float dist, float behind) {
    if (uAirOn < 0.5) {
        return light;
    }
    vec4 air = texelFetch(uFogTex, ivec2(gl_FragCoord.xy), 0);
    float share = clamp(dist / max(min(behind, AIR_REACH), 1.0), 0.0, 1.0);
    float shows = pow(air.a, share);
    return light * shows + air.rgb * (air.a < 0.999 ? (1.0 - shows) / (1.0 - air.a) : share);
}

float DistanceIn(sampler2D depth) {
    ivec2 p = ClampPixel(ivec2(gl_FragCoord.xy) * 2); // As the world pass finds the pixel it reads this one for
    return RayThrough(vec2(p) + 0.5, texelFetch(depth, p, 0).r).dist;
}

void main() {
    float r2 = dot(vCorner, vCorner);
    if (r2 >= 1.0) {
        fragColor = vec4(0.0);
        return;
    }
    vec2 p = vCorner * mix(1.7, 3.4, vChurn) + vSeed * 3.1;
    float billow = ValueNoise(p + vec2(0.0, -uChurnTime * mix(0.35, 5.0, vChurn))) * 0.65 + ValueNoise(p * 2.3 + 9.0) * 0.35;
    float round = max(1.0 - r2, 0.0);
    float alpha = round * round * smoothstep(0.15, 0.75, billow + round * 0.2) * min(vFade, 1.4) * MIST_OPACITY;

    float dist = length(vWorld - uEye);
    // The falls' own sheets are in the front depth, but don't hide the mist that rises at their feet
    float front = DistanceIn(uFrontDepth);
    float behind = min(DistanceIn(uSceneDepth), front + ROUND_MOST);
    // The share of the way through the round puff that lies before what stands behind it
    float halfway = vRadius * sqrt(round) + 1e-3;
    alpha *= clamp((behind - dist + halfway) / (2.0 * halfway), 0.0, 1.0);

    fragColor = vec4(ThroughAir(vLight, dist, front) * alpha, alpha);
}
)";

} // namespace Fast::PostFxShaders
