#pragma once

// Built-in GLSL for the experimental post-fx passes. Each fragment body follows the preludes its program asks for.
// Set LUS_POSTFX_SHADER_DIR to a folder holding <name>.glsl files to override (and hot-reload) any of them.

namespace Fast::PostFxShaders {

static const char* kFullscreenVs = R"(
out vec2 vUv;
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    vUv = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// With KEEP_PLANE, only what lies on the positive side of a plane casts: a window's light starts at its opening, so
// the wall around it and anything outside never shadow it
static const char* kShadowVs = R"(
in vec3 aPos;
uniform mat4 uLightViewProj;
#ifdef KEEP_PLANE
uniform vec4 uKeepPlane;
out float vKeep;
#endif
void main() {
#ifdef KEEP_PLANE
    vKeep = dot(uKeepPlane.xyz, aPos) + uKeepPlane.w;
#endif
    gl_Position = uLightViewProj * vec4(aPos, 1.0);
}
)";

static const char* kShadowFs = R"(
#ifdef KEEP_PLANE
in float vKeep;
#endif
out vec4 fragColor;
void main() {
#ifdef KEEP_PLANE
    if (vKeep < KEEP_MARGIN) {
        discard;
    }
#endif
    fragColor = vec4(1.0);
}
)";

// Alpha-tested casters (foliage, fences) keep their holes in the shadow map
static const char* kShadowCutoutVs = R"(
in vec3 aPos;
in vec2 aUv;
in vec2 aClamp;
uniform mat4 uLightViewProj;
out vec2 vUv;
out vec2 vClamp;
#ifdef KEEP_PLANE
uniform vec4 uKeepPlane;
out float vKeep;
#endif
void main() {
    vUv = aUv;
    vClamp = aClamp;
#ifdef KEEP_PLANE
    vKeep = dot(uKeepPlane.xyz, aPos) + uKeepPlane.w;
#endif
    gl_Position = uLightViewProj * vec4(aPos, 1.0);
}
)";

static const char* kShadowCutoutFs = R"(
in vec2 vUv;
in vec2 vClamp;
uniform sampler2D uTex;
#ifdef KEEP_PLANE
in float vKeep;
#endif
out vec4 fragColor;
void main() {
#ifdef KEEP_PLANE
    if (vKeep < KEEP_MARGIN) {
        discard;
    }
#endif
    // Same emulated clamp as the game's shader, so coordinates past the edge don't wrap into other texels
    vec2 uv = vUv;
    vec2 minUv = 0.5 / vec2(textureSize(uTex, 0));
    if (vClamp.x > 0.0) {
        uv.x = clamp(uv.x, minUv.x, vClamp.x);
    }
    if (vClamp.y > 0.0) {
        uv.y = clamp(uv.y, minUv.y, vClamp.y);
    }
    if (texture(uTex, uv).a < 0.5) {
        discard;
    }
    fragColor = vec4(1.0);
}
)";

// Multisampled G-buffer targets hold codes, which averaging samples would corrupt, so one sample is kept
static const char* kGBufferResolveFs = R"(
uniform sampler2DMS uNormalSamples;
uniform sampler2DMS uMaterialSamples;
uniform sampler2DMS uSurfaceNormalSamples;
uniform sampler2DMS uReliefSamples;
uniform sampler2DMS uMotionSamples;
layout(location = 0) out vec4 outNormal;
layout(location = 1) out vec4 outMaterial;
layout(location = 2) out vec4 outSurfaceNormal;
layout(location = 3) out vec4 outRelief;
layout(location = 4) out vec4 outMotion;
void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    outNormal = texelFetch(uNormalSamples, p, 0);
    outMaterial = texelFetch(uMaterialSamples, p, 0);
    outSurfaceNormal = texelFetch(uSurfaceNormalSamples, p, 0);
    outRelief = texelFetch(uReliefSamples, p, 0);
    outMotion = texelFetch(uMotionSamples, p, 0);
}
)";

// The depth the fog and depth of field measure to: the scene's, or where a mostly opaque surface of the translucent
// world lies nearer, that surface's, which it may not have written. Multisampled, the nearest of a pixel's samples.
static const char* kMultisampleDefines = "#define MULTISAMPLE 1\n";
static const char* kFrontDepthFs = R"(
uniform sampler2D uSceneDepth;
#ifdef MULTISAMPLE
uniform sampler2DMS uTranslucentSamples;
uniform int uSamples;
#else
uniform sampler2D uTranslucentDepth;
#endif
out vec4 fragColor;

const float NO_FRONT_SURFACE = 60000.0; // Pixels no such surface covers hold 65504
const float SAME_DEPTH = 0.998;         // Half floats round a surface that also wrote depth this close to it

// Its view depth, and the share of what lies behind it that shows
vec2 Translucent(ivec2 p) {
#ifdef MULTISAMPLE
    vec2 t = texelFetch(uTranslucentSamples, p, 0).rg;
    for (int i = 1; i < uSamples; i++) {
        vec2 s = texelFetch(uTranslucentSamples, p, i).rg;
        t = vec2(min(t.x, s.x), t.y + s.y);
    }
    return vec2(t.x, t.y / float(uSamples));
#else
    return texelFetch(uTranslucentDepth, p, 0).rg;
#endif
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec2 fragCoord = vec2(p) + 0.5;
    float depth = texelFetch(uSceneDepth, p, 0).r;
    vec2 translucent = Translucent(p);
    float w = translucent.x;
    if (w < NO_FRONT_SURFACE && w < LinearDepth(fragCoord, depth) * SAME_DEPTH) {
        depth = DepthAtViewDepth(fragCoord, w);
    }
    fragColor = vec4(depth, translucent.y, 0.0, 1.0);
}
)";

// The lit opaque world, drawn back into the game framebuffer
static const char* kCopyFs = R"(
uniform sampler2D uSceneColor;
out vec4 fragColor;
void main() {
    fragColor = vec4(texelFetch(uSceneColor, ivec2(gl_FragCoord.xy), 0).rgb, 1.0);
}
)";

// Random values and smooth noise, for vertex and fragment stages alike: kCore's passes and every plant
static const char* kNoise = R"(
// A random value from 0 to 1 at a point
float Hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// Four of them
vec4 Hash4(vec2 p) {
    vec4 p4 = fract(vec4(p.xyxy) * vec4(0.1031, 0.1030, 0.0973, 0.1099));
    p4 += dot(p4, p4.wzxy + 33.33);
    return fract((p4.xxyz + p4.yzzw) * p4.zywx);
}

// Smooth noise, 0 to 1: random values on a lattice of unit cells, blended across each cell
float ValueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(Hash12(i), Hash12(i + vec2(1.0, 0.0)), f.x), mix(Hash12(i + vec2(0.0, 1.0)), Hash12(i + 1.0), f.x),
               f.y);
}
)";

// The camera, the game's fog and light, and the helpers every pass shares.
// DEPTH_SCALE is how much of the depth range the game's shader draws into.
static const char* kPreludeCore = R"(
in vec2 vUv;

uniform mat4 uViewProj;
uniform mat4 uClipToWorld;
uniform vec3 uEye;
uniform vec4 uViewport;
uniform vec2 uTexSize;
uniform float uFogMul;
uniform float uFogOffset;
uniform vec3 uFogColor;
uniform float uTime;
uniform int uFrame;
uniform int uDebugView;

uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec3 uAmbientColor;
uniform vec3 uSceneLightColor; // The game's own main light, where uLightColor may be a sun shining into the room
uniform float uHasSun;
uniform float uRoomSun; // 1 in a room the sun shines into: what it reaches is lit further, the rest isn't in its shadow
uniform float uOpenSky; // 1 where the scene shows a sky, 0 in rooms and caves
uniform float uDimming; // Where no sky shows, how far everything is put in shadow from the scene's main light

const float PI = 3.14159265;
const float GOLDEN_ANGLE = 2.39996;
const float NO_SURFACE = 1e9; // Distance and view depth of the sky
const float SKY_VIEW_DEPTH = 60000.0; // ...as the half resolution passes keep it, which fits a half float

// PostFxDebugView
const int DEBUG_NONE = 0;
const int DEBUG_SHADOW = 1;
const int DEBUG_AO = 2;
const int DEBUG_GI = 3;
const int DEBUG_NORMALS = 4;
const int DEBUG_WORLD_POS = 5;
const int DEBUG_WATER = 6;
const int DEBUG_SHADOW_MAP = 7;
const int DEBUG_POINT_LIGHTS = 8;
const int DEBUG_WETNESS = 9;
const int DEBUG_FOG = 10;
const int DEBUG_MATERIALS = 11;
const int DEBUG_LIGHT_SOURCES = 12;

vec4 ClipAt(vec2 fragCoord, float depth) {
    vec2 ndc = (fragCoord - uViewport.xy) / uViewport.zw * 2.0 - 1.0;
    return vec4(ndc, (depth * 2.0 - 1.0) / DEPTH_SCALE, 1.0);
}

// xyz = world position, w = linear view depth
vec4 UnprojectDepth(vec2 fragCoord, float depth) {
    vec4 w = uClipToWorld * ClipAt(fragCoord, depth);
    return vec4(w.xyz, 1.0) / w.w;
}

vec3 Unproject(vec2 fragCoord, float depth) {
    return UnprojectDepth(fragCoord, depth).xyz;
}

// Linear view depth alone, which takes one row of the matrix
float LinearDepth(vec2 fragCoord, float depth) {
    vec4 row = vec4(uClipToWorld[0].w, uClipToWorld[1].w, uClipToWorld[2].w, uClipToWorld[3].w);
    return 1.0 / dot(row, ClipAt(fragCoord, depth));
}

// The depth a pixel's surface at linear view depth w has: LinearDepth turned around
float DepthAtViewDepth(vec2 fragCoord, float w) {
    vec4 row = vec4(uClipToWorld[0].w, uClipToWorld[1].w, uClipToWorld[2].w, uClipToWorld[3].w);
    vec4 clip = ClipAt(fragCoord, 0.5);
    float clipZ = (1.0 / w - dot(row.xyw, clip.xyw)) / row.z;
    return (clipZ * DEPTH_SCALE + 1.0) * 0.5;
}

// xy = framebuffer pixel, z = depth [0, 1], w = clip w (linear view depth)
vec4 Project(vec3 world) {
    vec4 clip = uViewProj * vec4(world, 1.0);
    vec3 ndc = clip.xyz / clip.w;
    return vec4((ndc.xy * 0.5 + 0.5) * uViewport.zw + uViewport.xy, ndc.z * DEPTH_SCALE * 0.5 + 0.5, clip.w);
}

// The N64's fog at a point, from its fog position (gSPFogPosition's multiplier and offset)
float GameFogAt(vec3 world, float mul, float offset) {
    vec4 clip = uViewProj * vec4(world, 1.0);
    return clamp((clip.z / clip.w * mul + offset) / 255.0, 0.0, 1.0);
}

// Matches the N64 fog the geometry was shaded with
float FogFactor(vec3 world) {
    return GameFogAt(world, uFogMul, uFogOffset);
}

// The part of a pixel's color that is the game's fog, which geometry is drawn already blended into: what is left is the
// surface's own, dimmed by the fog in front of it. Never more than the color, as some surfaces take less fog.
vec3 FogPart(vec3 color, float fog) {
    return min(uFogColor * fog, color);
}

// Letterboxed or shrunk views leave the rest of the framebuffer untouched
bool OutsideViewport(vec2 fragCoord) {
    return any(lessThan(fragCoord, uViewport.xy)) || any(greaterThanEqual(fragCoord, uViewport.xy + uViewport.zw));
}

bool IsSky(float depth) {
    return depth >= 0.99999;
}

// The sky has no position, so a ray through it aims at a point just short of the far plane
float FiniteDepth(float depth) {
    return min(depth, 0.5 + 0.4999 * DEPTH_SCALE);
}

// The nearest pixel on the framebuffer
ivec2 ClampPixel(ivec2 p) {
    return clamp(p, ivec2(0), ivec2(uTexSize) - 1);
}

// The view ray through a pixel, and how far along it the surface at that depth is
struct ViewRay {
    vec3 dir;
    float dist;
};

ViewRay RayThrough(vec2 fragCoord, float depth) {
    vec3 toSurface = Unproject(fragCoord, FiniteDepth(depth)) - uEye;
    float dist = length(toSurface);
    return ViewRay(toSurface / dist, IsSky(depth) ? NO_SURFACE : dist);
}

float InterleavedGradientNoise(vec2 fragCoord) {
    return fract(52.9829189 * fract(dot(fragCoord, vec2(0.06711056, 0.00583715))));
}

// Per-pixel noise that also changes every frame, for effects whose grain should not sit still
float FrameNoise(vec2 fragCoord) {
    return InterleavedGradientNoise(fragCoord + float(uFrame % 64) * 5.588238);
}

// The share of the light a scene keeps where Darkness puts all of it in shadow from its main light, as no sky shows:
// its ambient share, per channel. Surfaces and the air dim alike, whatever sun shines into the room.
vec3 DarknessKept() {
    vec3 ambientShare = clamp(uAmbientColor / (uAmbientColor + uSceneLightColor + vec3(1e-3)), 0.0, 1.0);
    return mix(vec3(1.0), ambientShare, uDimming);
}

float Luma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

mat2 Rotation(float a) {
    float s = sin(a), c = cos(a);
    return mat2(c, s, -s, c);
}

// Schlick's fresnel weight: 0 head-on, 1 at a grazing angle
float FresnelWeight(float cosTheta) {
    float f = 1.0 - clamp(cosTheta, 0.0, 1.0);
    float f2 = f * f;
    return f2 * f2 * f;
}

// Henyey-Greenstein scattering toward the viewer, relative to scattering evenly in every direction
float Phase(float g, float cosTheta) {
    return (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * cosTheta, 1.5);
}

// Light in shafts scatters mostly onward from where it comes from, but enough to every side that the shafts show when
// they cross the view
float ShaftPhase(vec3 dir, vec3 toLight, float onward) {
    return 0.3 + onward * Phase(0.5, dot(dir, toLight));
}

// x = where a ray enters a box, y = where it leaves, in units of dir; y < x when it misses
vec2 RayBox(vec3 origin, vec3 dir, vec3 lo, vec3 hi) {
    vec3 safe = mix(vec3(1e-6), dir, greaterThan(abs(dir), vec3(1e-6)));
    vec3 t0 = (lo - origin) / safe;
    vec3 t1 = (hi - origin) / safe;
    vec3 enter = min(t0, t1);
    vec3 leave = max(t0, t1);
    return vec2(max(max(enter.x, enter.y), enter.z), min(min(leave.x, leave.y), leave.z));
}

// Sample offsets in a unit disk
const vec2 kDisk12[12] = vec2[](vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.696, 0.457), vec2(-0.203, 0.621),
                                vec2(0.962, -0.195), vec2(0.473, -0.480), vec2(0.519, 0.767), vec2(0.185, -0.893),
                                vec2(0.507, 0.064), vec2(0.896, 0.412), vec2(-0.322, -0.933), vec2(-0.792, -0.598));
const vec2 kDisk8[8] = vec2[](vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.203, 0.621), vec2(0.962, -0.195),
                              vec2(0.519, 0.767), vec2(0.185, -0.893), vec2(0.896, 0.412), vec2(-0.792, -0.598));

float Peak(vec3 c) {
    return max(max(c.r, c.g), c.b);
}

// Light past the knee eases toward white instead of clipping at it. Each channel eases on its own, and the share of the
// brightest one past white spills into the others, so an overexposed highlight fades to white, as on film, instead of
// flattening into a patch of its own color. Colors within white keep their saturation.
vec3 Highlight(vec3 c, float knee) {
    float peak = Peak(c);
    if (peak <= knee) {
        return c;
    }
    float room = max(1.0 - knee, 1e-3);
    vec3 eased = min(c, knee) + room * (1.0 - exp(-max(c - knee, 0.0) / room));
    return mix(eased, vec3(Peak(eased)), max(1.0 - 1.0 / peak, 0.0));
}

// What reflections show of the unlit surroundings off the screen
vec3 Surroundings() {
    return uAmbientColor * 0.5 * DarknessKept();
}

// Outdoors the fog has the sky's color. Where there is no sky it can be any color, which nothing there shows.
vec3 SkyColor(vec3 dir) {
    if (uOpenSky < 0.5) {
        return Surroundings();
    }
    vec3 zenith = uFogColor * vec3(0.75, 0.85, 1.1) + vec3(0.02, 0.04, 0.08);
    return mix(uFogColor, zenith, clamp(dir.y * 1.5, 0.0, 1.0));
}

// xyz = world position, w = linear view depth of a depth texture's pixel
vec4 PosAt(sampler2D depthTex, ivec2 p) {
    ivec2 q = ClampPixel(p);
    return UnprojectDepth(vec2(q) + 0.5, texelFetch(depthTex, q, 0).r);
}

// The surface normal from its depth. Picks the flatter neighbor on each axis so silhouettes don't smear normals, by
// view depth alone, so only the two it picks are unprojected; at the edge of the texture there is only one.
vec3 ReconstructNormal(sampler2D depthTex, ivec2 p, vec4 center) {
    ivec2 last = ivec2(uTexSize) - 1;
    ivec2 pl = ClampPixel(p + ivec2(-1, 0)), pr = ClampPixel(p + ivec2(1, 0));
    ivec2 pd = ClampPixel(p + ivec2(0, -1)), pu = ClampPixel(p + ivec2(0, 1));
    float l = texelFetch(depthTex, pl, 0).r, r = texelFetch(depthTex, pr, 0).r;
    float d = texelFetch(depthTex, pd, 0).r, u = texelFetch(depthTex, pu, 0).r;
    bool left = p.x >= last.x || (p.x > 0 && abs(LinearDepth(vec2(pl) + 0.5, l) - center.w) <
                                                 abs(LinearDepth(vec2(pr) + 0.5, r) - center.w));
    bool down = p.y >= last.y || (p.y > 0 && abs(LinearDepth(vec2(pd) + 0.5, d) - center.w) <
                                                 abs(LinearDepth(vec2(pu) + 0.5, u) - center.w));
    vec3 x = Unproject(vec2(left ? pl : pr) + 0.5, left ? l : r);
    vec3 y = Unproject(vec2(down ? pd : pu) + 0.5, down ? d : u);
    vec3 dx = left ? center.xyz - x : x - center.xyz;
    vec3 dy = down ? center.xyz - y : y - center.xyz;
    vec3 c = cross(dx, dy);
    float len2 = dot(c, c);
    if (len2 <= 0.0) {
        return normalize(uEye - center.xyz);
    }
    vec3 n = c * inversesqrt(len2);
    return dot(n, uEye - center.xyz) < 0.0 ? -n : n;
}
)";

// The sun's shadow cascades, and the sky map's views of where rain and lightning reach
static const char* kPreludeShadows = R"(
// Two shadow cascades side by side in one atlas: [0] near and detailed, [1] far and coarse
uniform mat4 uLightViewProj[2];
uniform float uShadowSoftness;
uniform float uShadowTexel[2];
uniform float uShadowsValid;

// Two orthographic depth views side by side: [0] straight down, for where rain and snow reach, [1] from the lightning
uniform sampler2DShadow uSkyMap;
uniform mat4 uSkyViewProj[2];
uniform float uRainMapValid;
uniform vec3 uLightningDir;
uniform float uLightningFlash; // 0 when no strike is lighting the scene

const float FAR_CASCADE_BIAS = 0.001;
const float SKY_MAP_BIAS = 0.0004;

vec3 ShadowCoord(int cascade, vec3 world) {
    vec4 lp = uLightViewProj[cascade] * vec4(world, 1.0);
    return lp.xyz / lp.w * 0.5 + 0.5;
}

// Distance from a cascade's border in its own [0, 1] space; negative when outside
float CascadeEdge(vec3 uvz) {
    vec2 e = min(uvz.xy, 1.0 - uvz.xy);
    return uvz.z > 1.0 ? -1.0 : min(e.x, e.y);
}

// Single hardware-compared tap, clamped inside one half of a two-view atlas. atlasTexel is a texel of the atlas.
float AtlasTap(sampler2DShadow atlas, int view, vec2 uv, float z, float atlasTexel) {
    float lo = float(view) * 0.5 + atlasTexel;
    float x = clamp((clamp(uv.x, 0.0, 1.0) + float(view)) * 0.5, lo, lo + 0.5 - 2.0 * atlasTexel);
    return textureLod(atlas, vec3(x, clamp(uv.y, 0.0, 1.0), z), 0.0);
}

// A single tap of the far cascade, for effects that march through the air. 1 when lit or outside the cascade.
float FarCascadeTap(sampler2DShadow shadowMap, vec3 world, float atlasTexel) {
    vec3 uvz = ShadowCoord(1, world);
    return CascadeEdge(uvz) > 0.0 ? AtlasTap(shadowMap, 1, uvz.xy, uvz.z - FAR_CASCADE_BIAS, atlasTexel) : 1.0;
}

// Hardware-compared PCF over a rotated Poisson disk. Returns 1 when fully lit.
float SampleCascade(sampler2DShadow shadowMap, int cascade, vec3 world, vec3 normal, float nDotL, mat2 rot) {
    vec3 offsetPos = world + normal * uShadowTexel[cascade] * (1.5 + 2.0 * (1.0 - abs(nDotL)));
    vec3 uvz = ShadowCoord(cascade, offsetPos);
    // In cascade space a texel is twice as wide as in the atlas
    vec2 atlasTexel = vec2(1.0) / vec2(textureSize(shadowMap, 0));
    vec2 texel = atlasTexel * vec2(2.0, 1.0);
    float bias = texel.y * 0.5;
    float lit = 0.0;
    for (int i = 0; i < 12; i++) {
        vec2 o = rot * kDisk12[i] * uShadowSoftness * texel;
        lit += AtlasTap(shadowMap, cascade, uvz.xy + o, uvz.z - bias, atlasTexel.x);
    }
    return lit / 12.0;
}

// Uses the near cascade where it covers the point, cross-fading into the far one near its border
float SampleShadow(sampler2DShadow shadowMap, vec3 world, vec3 normal, float noise) {
    const float NEAR_BLEND = 0.1; // Width of the cross-fade, in the near cascade's [0, 1] space
    const float FAR_FADE = 0.08;  // Width over which shadows fade out at the far cascade's border
    float nDotL = dot(normal, uLightDir);
    mat2 rot = Rotation(noise * 2.0 * PI);
    float nearEdge = CascadeEdge(ShadowCoord(0, world));
    float nearLit = nearEdge > 0.0 ? SampleCascade(shadowMap, 0, world, normal, nDotL, rot) : 1.0;
    if (nearEdge > NEAR_BLEND) {
        return nearLit;
    }

    float farEdge = CascadeEdge(ShadowCoord(1, world));
    if (farEdge <= 0.0) {
        return 1.0;
    }
    float farLit = SampleCascade(shadowMap, 1, world, normal, nDotL, rot);
    farLit = mix(1.0, farLit, smoothstep(0.0, FAR_FADE, farEdge));
    return nearEdge > 0.0 ? mix(farLit, nearLit, nearEdge / NEAR_BLEND) : farLit;
}

// How open a point is toward one of the sky map's views: 1 when nothing above it blocks that view
float SkyVisibility(int view, vec3 world, float radiusTexels, float noise) {
    vec4 lp = uSkyViewProj[view] * vec4(world, 1.0);
    vec3 uvz = lp.xyz / lp.w * 0.5 + 0.5;
    if (CascadeEdge(uvz) <= 0.0) {
        return 1.0;
    }
    vec2 atlasTexel = vec2(1.0) / vec2(textureSize(uSkyMap, 0));
    vec2 radius = atlasTexel * vec2(2.0, 1.0) * radiusTexels;
    mat2 rot = Rotation(noise * 2.0 * PI);
    float lit = 0.0;
    for (int i = 0; i < 8; i++) {
        lit += AtlasTap(uSkyMap, view, uvz.xy + rot * kDisk8[i] * radius, uvz.z - SKY_MAP_BIAS, atlasTexel.x);
    }
    return lit / 8.0;
}
)";

// Local lights (torches, flames, fairies)
static const char* kPreludeLights = R"(
const int MAX_POINT_LIGHTS = 16;
uniform int uPointCount;
uniform vec3 uPointPos[MAX_POINT_LIGHTS];
uniform vec3 uPointColor[MAX_POINT_LIGHTS];
uniform float uPointRadius[MAX_POINT_LIGHTS]; // The game's own; halos keep it
uniform float uPointRange[MAX_POINT_LIGHTS];  // How many times its radius each one reaches
uniform float uPointHalo[MAX_POINT_LIGHTS];   // How strongly the air around each one glows
uniform int uPointFalloff;                    // PostFxPointFalloff
uniform float uPointStrength;                 // The local lights' strength setting
uniform float uPointGain; // How much more local lights stand out in this scene's light, at the edge of their reach

float PointReach(int i) {
    return uPointRadius[i] * uPointRange[i];
}

// How much of a local light reaches distSq from it, 1 at the light, as surfaces and the air take it
float PointFalloff(int i, float distSq) {
    float reach = PointReach(i);
    float reachSq = reach * reach;
    if (uPointFalloff == 0) { // POSTFX_FALLOFF_GAME
        return 1.0 - distSq / reachSq;
    }
    // Halves at the game's radius, the window easing it to 0 at the reach
    float radius = uPointRadius[i];
    float window = clamp(1.0 - distSq * distSq / (reachSq * reachSq), 0.0, 1.0);
    return radius * radius / (distSq + radius * radius) * window * window;
}

// Glow in the air around a local light: its light scattered along the view ray up to the first surface, with a soft
// core so it stays bright near the light and fades over its range. Integrated exactly, so it never flickers.
float HaloGlow(int i, vec3 dir, float sceneDist) {
    if (uPointHalo[i] <= 0.0) {
        return 0.0;
    }
    float r = uPointRadius[i];
    vec3 toLight = uPointPos[i] - uEye;
    float along = dot(toLight, dir);
    float h2 = max(dot(toLight, toLight) - along * along, 0.0);
    if (h2 >= r * r) {
        return 0.0;
    }
    float halfChord = sqrt(r * r - h2);
    float s0 = max(-along, -halfChord);
    float s1 = min(sceneDist - along, halfChord);
    if (s1 <= s0) {
        return 0.0;
    }
    float core = clamp(r * 0.06, 8.0, 60.0);
    float k = sqrt(h2 + core * core);
    return core * (atan(s1 / k) - atan(s0 / k)) / k * (1.0 - h2 / (r * r)) * 0.25 * uPointHalo[i];
}

vec3 Halos(vec3 dir, float sceneDist) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uPointCount; i++) {
        total += uPointColor[i] * HaloGlow(i, dir, sceneDist);
    }
    return total;
}

// In a dark scene local lights stand out more. The boost lifts the dim edge of their reach and eases toward
// NEAR_GAIN at the light itself, so what stands right beside a torch isn't lit far past white.
float PointBoost(float light) {
    const float NEAR_GAIN = 1.5;
    float nearGain = min(NEAR_GAIN, uPointGain);
    return light * uPointGain / (1.0 + light * (uPointGain - nearGain) / nearGain);
}
)";

// The local lights' shadows. After kPreludeCore and kPreludeLights.
static const char* kPreludePointShadows = R"(
const int MAX_POINT_SHADOWS = 4;
uniform int uPointSlot[MAX_POINT_LIGHTS]; // Shadow atlas row, -1 without a shadow
uniform mat4 uPointFaceViewProj[MAX_POINT_SHADOWS * 6];
uniform sampler2DShadow uPointShadowMap;
uniform float uPointShadowBias[MAX_POINT_SHADOWS]; // Depth bias per atlas row
uniform float uPointShadowShown[MAX_POINT_SHADOWS]; // How much of each shadow shows

// The cube face looking along the major axis of the light-to-point direction
int CubeFace(vec3 d) {
    vec3 a = abs(d);
    if (a.x >= a.y && a.x >= a.z) {
        return d.x > 0.0 ? 0 : 1;
    }
    if (a.y >= a.z) {
        return d.y > 0.0 ? 2 : 3;
    }
    return d.z > 0.0 ? 4 : 5;
}

// PCF in one light's row of the cube face atlas. Returns 1 when fully lit.
float SamplePointShadow(int light, vec3 pos, vec3 n, mat2 rot) {
    const float RADIUS_TEXELS = 1.5;
    int slot = uPointSlot[light];
    float bias = uPointShadowBias[slot];
    vec3 lightPos = uPointPos[light];
    float faceTexels = float(textureSize(uPointShadowMap, 0).y) / float(MAX_POINT_SHADOWS);
    // A face texel covers about 2.2 * distance / faceTexels world units; offset along the normal by a couple of them
    float texelWorld = 2.2 * length(pos - lightPos) / faceTexels;
    vec3 p = pos + n * texelWorld * 2.0;
    int face = CubeFace(p - lightPos);
    vec4 clip = uPointFaceViewProj[slot * 6 + face] * vec4(p, 1.0);
    vec3 uvz = clip.xyz / clip.w * 0.5 + 0.5;

    vec2 tile = vec2(1.0 / 6.0, 1.0 / float(MAX_POINT_SHADOWS));
    float faceTexel = 1.0 / faceTexels;
    float lit = 0.0;
    for (int i = 0; i < 8; i++) {
        vec2 uv = clamp(uvz.xy + rot * kDisk8[i] * RADIUS_TEXELS * faceTexel, faceTexel, 1.0 - faceTexel);
        vec2 atlasUv = (vec2(float(face), float(slot)) + uv) * tile;
        lit += textureLod(uPointShadowMap, vec3(atlasUv, uvz.z - bias), 0.0);
    }
    return mix(1.0, lit / 8.0, uPointShadowShown[slot]);
}
)";

// The G-buffer the opaque world is drawn into. From texture packs' LabPBR maps: [normal] rgb = the normal map's tilt as
// a world-space offset along the surface, a = its AO; [material] the "_s" map with emission moved up a step. Zero alpha
// means no map. [surface normal] rgb = a lit model's own world-space normal, a = 1 where there is one.
static const char* kPreludeGBuffer = R"(
uniform sampler2D uGBufferNormal;
uniform sampler2D uGBufferMaterial;
uniform sampler2D uGBufferSurfaceNormal;
uniform sampler2D uGBufferRelief;
uniform float uGBufferValid;        // The map targets hold this frame's maps
uniform float uSurfaceNormalsValid; // The surface normal target holds this frame's normals
uniform float uNormalMapStrength;
uniform float uSpecularStrength;

struct GBufferTexel {
    vec4 normal;
    vec4 material;
};

GBufferTexel GBufferAt(ivec2 p) {
    if (uGBufferValid < 0.5) {
        return GBufferTexel(vec4(0.0), vec4(0.0));
    }
    return GBufferTexel(texelFetch(uGBufferNormal, p, 0), texelFetch(uGBufferMaterial, p, 0));
}

// The normal the surface is lit with. Lit models have their own, smooth across their faces, where the one from depth
// is flat on each face and would show every one of them. Double-sided faces seen from behind have theirs turned away,
// so it is turned to the side the flat one faces. Grass, too thin for a normal from depth, writes one already turned
// (alpha GRASS_NORMAL_ALPHA, where other surfaces write 1). So do plants on walls (WALL_PLANT_NORMAL_ALPHA), which are
// lit as their wall is: without a model's own shading, so turned from the sun they are in shadow. litModel is set
// where the normal is a model's, whose shading darkens faces turned from the sun.
vec3 SurfaceNormal(sampler2D depthTex, ivec2 p, vec4 pos, out bool litModel) {
    vec4 model = uSurfaceNormalsValid > 0.5 ? texelFetch(uGBufferSurfaceNormal, p, 0) : vec4(0.0);
    vec3 n = model.rgb * 2.0 - 1.0;
    float len2 = dot(n, n);
    litModel = model.a > 0.0 && len2 >= 0.25;
    if (!litModel) {
        return ReconstructNormal(depthTex, p, pos);
    }
    n *= inversesqrt(len2);
    if (abs(model.a - WALL_PLANT_NORMAL_ALPHA) < 0.1) {
        litModel = false;
        return n;
    }
    if (abs(model.a - GRASS_NORMAL_ALPHA) < 0.1) {
        return n;
    }
    return dot(n, ReconstructNormal(depthTex, p, pos)) < 0.0 ? -n : n;
}

// How far down its normal map's heights the surface lies, from 0 at the top to 1 at the deepest, and the line the map's
// gaps lie under. Both are 0 without heights.
vec2 ReliefAt(ivec2 p) {
    return uGBufferValid > 0.5 ? texelFetch(uGBufferRelief, p, 0).rg : vec2(0.0);
}

bool HasMaps(GBufferTexel g) {
    return g.normal.a > 0.0 || g.material.a > 0.0;
}

// The surface normal with its texture's normal map applied, rebuilt around n, the normal without the map
vec3 MappedNormal(GBufferTexel g, vec3 n) {
    if (g.normal.a <= 0.0) {
        return n;
    }
    vec3 offset = g.normal.rgb * 2.0 - 1.0;
    offset -= n * dot(offset, n);
    float tilt = min(dot(offset, offset), 1.0);
    // Never fully flat against the surface, so the sum can't vanish
    return normalize(n * sqrt(max(1.0 - tilt, 1e-4)) + offset * uNormalMapStrength);
}

// Occlusion painted into the normal map, 1 without one
float MappedAo(GBufferTexel g) {
    return g.normal.a <= 0.0 ? 1.0 : mix(1.0, g.normal.a, min(uNormalMapStrength, 1.0));
}

// How much the normal map's tilt changes between neighboring pixels. Detail finer than a pixel can't show as sharp
// highlights without flickering, so it widens them instead (geometric specular anti-aliasing).
float NormalMapVariance(GBufferTexel g, ivec2 p) {
    if (g.normal.a <= 0.0) {
        return 0.0;
    }
    ivec2 last = textureSize(uGBufferNormal, 0) - 1;
    vec4 x = texelFetch(uGBufferNormal, min(p + ivec2(1, 0), last), 0);
    vec4 y = texelFetch(uGBufferNormal, min(p + ivec2(0, 1), last), 0);
    vec3 dx = x.a > 0.0 ? (x.rgb - g.normal.rgb) * 2.0 : vec3(0.0);
    vec3 dy = y.a > 0.0 ? (y.rgb - g.normal.rgb) * 2.0 : vec3(0.0);
    return 0.25 * (dot(dx, dx) + dot(dy, dy)) * uNormalMapStrength * uNormalMapStrength;
}

// A texture's LabPBR material map, decoded. Surfaces without one are rough and dull, which leaves them as they were.
struct Material {
    bool valid;
    float smoothness; // Perceptual
    float alpha;      // GGX roughness
    vec3 f0;          // Reflectance head-on; metals reflect in color
    bool metal;
    float porosity;
    float sss; // Subsurface scattering: how much light passes through
    float emission;
};

// LabPBR's F0 values: up to 229 are reflectances, 230 to 237 name metals, and from 238 up the metal reflects in its
// texture's color, here with the brightness of that color in the code
const float FIRST_METAL = 230.0;
const float FIRST_ALBEDO_METAL = 238.0;
const float LAST_POROSITY = 64.0; // Above it, blue is subsurface scattering
const float MAX_SPECULAR_VARIANCE = 0.18;
const float SPECULAR_LIMIT = 32.0;

const vec3 kMetalF0[8] = vec3[8](vec3(0.56, 0.57, 0.58), // Iron
                                 vec3(1.00, 0.71, 0.29), // Gold
                                 vec3(0.91, 0.92, 0.92), // Aluminum
                                 vec3(0.55, 0.56, 0.55), // Chrome
                                 vec3(0.95, 0.64, 0.54), // Copper
                                 vec3(0.63, 0.63, 0.63), // Lead
                                 vec3(0.67, 0.64, 0.59), // Platinum
                                 vec3(0.95, 0.93, 0.88)  // Silver
);

// litColor is the surface as the game drew it, the only color left of it. A metal reflecting in its own color takes
// the hue from it and the brightness from its code, so it reflects the same in shade as in the sun.
Material MaterialFrom(GBufferTexel g, ivec2 p, vec3 litColor) {
    Material m = Material(false, 0.0, 1.0, vec3(0.04), false, 0.0, 0.0, 0.0);
    if (g.material.a <= 0.0) {
        return m;
    }
    m.valid = true;
    m.smoothness = g.material.r;
    float alpha = max((1.0 - m.smoothness) * (1.0 - m.smoothness), 0.02);
    m.alpha = sqrt(min(alpha * alpha + min(2.0 * NormalMapVariance(g, p), MAX_SPECULAR_VARIANCE), 1.0));
    float f0 = floor(g.material.g * 255.0 + 0.5);
    if (f0 >= FIRST_ALBEDO_METAL) {
        m.metal = true;
        float brightness = (f0 - FIRST_ALBEDO_METAL) / (255.0 - FIRST_ALBEDO_METAL);
        m.f0 = clamp(litColor / max(Luma(litColor), 1e-3) * brightness, 0.0, 1.0);
    } else if (f0 >= FIRST_METAL) {
        m.metal = true;
        m.f0 = kMetalF0[int(f0 - FIRST_METAL)];
    } else {
        m.f0 = vec3(g.material.g);
    }
    float b = g.material.b * 255.0;
    bool porous = b < LAST_POROSITY + 0.5;
    m.porosity = porous ? b / LAST_POROSITY : 0.0;
    m.sss = porous ? 0.0 : (b - LAST_POROSITY - 1.0) / (255.0 - LAST_POROSITY - 1.0);
    m.emission = max(g.material.a * 255.0 - 1.0, 0.0) / 254.0;
    return m;
}

// How wet a surface is, and the water standing on it
struct Wetness {
    float wet;    // Soaked
    float film;   // Thin water over uneven ground
    float puddle; // Level, rippling water
};

Wetness Dry() {
    return Wetness(0.0, 0.0, 0.0);
}

// Soaked surfaces are darker and a little richer, standing water darker still. With a material map, porous surfaces
// soak up more and darken further, while dense ones stay lighter and metals, which can't soak, don't darken.
vec3 Soak(vec3 color, Material mat, Wetness w) {
    float soaked = !mat.valid ? 0.6 : mat.metal ? 1.0 : mix(0.9, 0.45, mat.porosity);
    vec3 result = color * mix(1.0, soaked, w.wet) * mix(1.0, 0.85, w.film) * mix(1.0, 0.75, w.puddle);
    float richer = mat.metal ? 0.0 : 0.2;
    return max(mix(vec3(Luma(result)), result, 1.0 + richer * w.wet), 0.0);
}

// GGX reflectance toward v of light arriving along l, with Schlick fresnel and Smith visibility. The light's own
// falloff with the angle it arrives at is left to the caller.
vec3 SpecularLobe(vec3 n, vec3 v, vec3 l, float alpha, vec3 f0) {
    float nl = max(dot(n, l), 0.0);
    if (nl <= 0.0) {
        return vec3(0.0);
    }
    vec3 h = normalize(v + l);
    float nv = max(dot(n, v), 1e-3);
    float nh = max(dot(n, h), 0.0);
    float a2 = alpha * alpha;
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float k = alpha * 0.5;
    float vis = 0.25 / ((nl * (1.0 - k) + k) * (nv * (1.0 - k) + k));
    vec3 fresnel = f0 + (1.0 - f0) * FresnelWeight(dot(v, h));
    // Very smooth surfaces focus the lobe into a spike; ease it toward a limit so the core still has a gradient
    vec3 lobe = a2 / (PI * d * d) * vis * fresnel;
    return lobe / (1.0 + lobe / SPECULAR_LIMIT);
}

// How much more (or less) light from dir the mapped surface catches than the unmapped one. The game's own lighting
// already shades the unmapped surface, so the map only scales it.
float NormalMapShade(vec3 mapped, vec3 n, vec3 dir) {
    const float k = 0.3; // Keeps light at grazing angles from blowing the ratio up
    return clamp((max(dot(mapped, dir), 0.0) + k) / (max(dot(n, dir), 0.0) + k), 0.3, 1.7);
}
)";

// Opaque stage, pass 1: shadows, ambient occlusion and bounce light at half resolution. The composite lights each
// pixel with the local lights itself, so every light keeps its own direction.
// outLight: r = how much of a lightning strike reaches the surface, g = sun visibility (1 = lit), a = view depth.
// outBounce: rgb = bounce light, a = AO (1 = open).
// outPointShadow: visibility of each shadowed local light, by its shadow atlas row (1 = lit).
// outWindow: how much of each window's light reaches the surface, by window (0 = none).
static const char* kLightingFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uSceneDepth;
uniform sampler2DShadow uShadowMap;
uniform float uShadowsOn;
uniform float uAoOn;
uniform float uBounceOn;
uniform float uAoRadius;
uniform float uFrameNoise; // Frames are blended together, so the noise changes every frame

layout(location = 0) out vec4 outLight;
layout(location = 1) out vec4 outBounce;
layout(location = 2) out vec4 outPointShadow;
layout(location = 3) out vec4 outWindow;
const float SELF_SHADOW_START = -0.02; // n.l where a face turned from the sun starts to catch its light
const float MODEL_SHADOW_FULL = 0.25;  // n.l from which a lit model takes the shadow map's shadows in full

// Faces turned from the light are in their own shadow, whatever the shadow map says. A lit model's own shading already
// darkens them, so on it shadows fade out as it turns away instead. Its smooth normals also turn away before its flat
// faces do, which the shadow map would otherwise shade in blotches.
float SunVisibility(vec3 pos, vec3 n, bool litModel, float noise) {
    float nDotL = dot(n, uLightDir);
    if (litModel) {
        float facing = smoothstep(0.0, MODEL_SHADOW_FULL, nDotL);
        return facing > 0.0 ? mix(1.0, SampleShadow(uShadowMap, pos, n, noise), facing) : 1.0;
    }
    return nDotL > SELF_SHADOW_START
               ? SampleShadow(uShadowMap, pos, n, noise) * smoothstep(SELF_SHADOW_START, 0.12, nDotL)
               : 0.0;
}

// How much of each shadowed local light reaches pos, by its shadow atlas row. Lights that can't reach it leave 1.
vec4 PointShadows(vec3 pos, vec3 n, mat2 rot) {
    vec4 visibility = vec4(1.0);
    for (int i = 0; i < uPointCount; i++) {
        int slot = uPointSlot[i];
        vec3 toLight = uPointPos[i] - pos;
        float r = PointReach(i);
        if (slot >= 0 && dot(toLight, toLight) < r * r && dot(n, toLight) > 0.0) {
            visibility[slot] = SamplePointShadow(i, pos, n, rot);
        }
    }
    return visibility;
}

// A lightning strike lights everything turned toward it that it can see
float Lightning(vec3 pos, vec3 n, float noise) {
    float nDotL = dot(n, uLightningDir);
    if (uLightningFlash <= 0.0 || nDotL <= 0.0) {
        return 0.0;
    }
    return nDotL * SkyVisibility(1, pos + n * 8.0, 1.0, noise);
}

// Occlusion (a) and the light bouncing off the occluders (rgb), from hemisphere samples around n that are rotated
// per pixel and resolved by the composite's blur
vec4 BounceAndAo(vec4 pos, vec3 n, float noise) {
    const int SAMPLES = 12;
    const float DEPTH_BIAS = 2.0;
    vec3 t = normalize(abs(n.y) < 0.99 ? cross(n, vec3(0.0, 1.0, 0.0)) : cross(n, vec3(1.0, 0.0, 0.0)));
    vec3 b = cross(n, t);
    float occlusion = 0.0;
    float weightSum = 0.0;
    vec3 bounce = vec3(0.0);
    for (int i = 0; i < SAMPLES; i++) {
        float fi = (float(i) + noise) / float(SAMPLES);
        float r = sqrt(fi);
        float a = fi * float(SAMPLES) * GOLDEN_ANGLE;
        vec3 dir = (t * cos(a) * r + b * sin(a) * r + n * sqrt(1.0 - r * r)) * uAoRadius * mix(0.15, 1.0, fi * fi);
        vec4 sp = Project(pos.xyz + dir);
        if (sp.x < 0.0 || sp.y < 0.0 || sp.x >= uTexSize.x || sp.y >= uTexSize.y) {
            continue;
        }
        ivec2 sPix = ivec2(sp.xy);
        float hitDepth = texelFetch(uSceneDepth, sPix, 0).r;
        weightSum += 1.0;
        // The sky never occludes. GLES's squeezed depth puts it past the far plane, where it unprojects behind the eye.
        if (IsSky(hitDepth)) {
            continue;
        }
        float hitW = LinearDepth(vec2(sPix) + 0.5, hitDepth);
        if (hitW >= sp.w - DEPTH_BIAS) {
            continue;
        }
        float occluded = smoothstep(0.0, 1.0, uAoRadius / max(abs(pos.w - hitW), 1e-3));
        occlusion += occluded;
        if (uBounceOn > 0.5 && occluded > 0.0) {
            // Light bouncing off the occluder, weighted by how much it faces us
            vec3 hit = Unproject(vec2(sPix) + 0.5, hitDepth);
            float cosTheta = max(dot(normalize(hit - pos.xyz + 1e-4), n), 0.0);
            bounce += texelFetch(uSceneColor, sPix, 0).rgb * occluded * cosTheta;
        }
    }
    return weightSum > 0.0 ? vec4(bounce, weightSum - occlusion) / weightSum : vec4(0.0, 0.0, 0.0, 1.0);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy) * 2;
    float depth = texelFetch(uSceneDepth, clamp(p, ivec2(0), ivec2(uTexSize) - 1), 0).r;
    outLight = vec4(0.0, 1.0, 0.0, SKY_VIEW_DEPTH);
    outBounce = vec4(0.0, 0.0, 0.0, 1.0);
    outPointShadow = vec4(1.0);
    outWindow = vec4(0.0);
    if (IsSky(depth) || OutsideViewport(vec2(p) + 0.5)) {
        return;
    }
    vec4 pos = UnprojectDepth(vec2(p) + 0.5, depth);
    outLight.a = min(pos.w, SKY_VIEW_DEPTH);
    // Nothing shows on surfaces the game's fog has swallowed
    if (FogFactor(pos.xyz) >= 0.999 && uDebugView == DEBUG_NONE) {
        return;
    }

    bool litModel;
    vec3 n = SurfaceNormal(uSceneDepth, p, pos, litModel);
    float noise = uFrameNoise > 0.5 ? FrameNoise(gl_FragCoord.xy) : InterleavedGradientNoise(gl_FragCoord.xy);

    float visibility = uRoomSun > 0.5 ? 0.0 : 1.0; // Without a shadow map no room is known to let it in
    if (uShadowsOn > 0.5 && uHasSun > 0.5) {
        visibility = SunVisibility(pos.xyz, n, litModel, noise);
    }
    if (uHasSun > 0.5) {
        visibility *= CloudShadow(pos.xyz);
    }
    if (uAoOn > 0.5 || uBounceOn > 0.5) {
        outBounce = BounceAndAo(pos, n, noise);
    }

    outLight.rg = vec2(Lightning(pos.xyz, n, noise), visibility);
    mat2 rot = Rotation(noise * 2.0 * PI);
    outPointShadow = PointShadows(pos.xyz, n, rot);
    outWindow = WindowLights(pos.xyz, n, rot);
}
)";

// Opaque stage, pass 2: depth-aware blur of the lighting terms, then apply them to the scene
static const char* kOpaqueCompositeFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uSceneDepth;
uniform sampler2D uLightTex;
uniform sampler2D uBounceTex;
uniform sampler2D uPointShadowTex;
uniform sampler2D uWindowTex;
uniform float uShadowStrength;
uniform float uAoStrength;
uniform float uBounceStrength;
uniform int uPointSlot[MAX_POINT_LIGHTS]; // Row in uPointShadowTex's channels, -1 without a shadow
uniform bool uAnyPointShadow;             // Some light has a row in uPointShadowTex
uniform float uPointLamp[MAX_POINT_LIGHTS]; // World units around each light that its lamp spans, 0 for none
uniform int uRoomLightCount; // The game's directional lights where no sky lights the scene
uniform vec3 uRoomLightDir[2];
uniform vec3 uRoomLightColor[2];
uniform float uRoomLight; // How strongly they shade the maps
uniform vec3 uLightningLight; // Color of the strike at its current brightness
uniform float uFloatTarget; // The target holds light brighter than white

layout(location = 0) out vec4 fragColor;
// r = share of the surface's light, without the fog, that reflections leave on top: highlights and glow; g = caustics
// left to the water's surface
layout(location = 1) out vec4 outKept;
layout(location = 2) out vec4 outWet; // r = wet, g = film, b = puddle, for the reflections on them

const float LIGHT_KNEE = 0.7;  // Where added light starts easing into white
const float WET_ROUGHNESS = 0.55; // Of a material's roughness, what is left of it soaked
const float METAL_DIFFUSE = 0.75; // Share of its diffuse light a polished metal keeps

// The half resolution lighting terms at a full resolution pixel
struct Lighting {
    float lightning;  // How much of a strike reaches the surface
    vec4 pointShadow; // Visibility of each shadowed local light
    vec4 window;      // How much of each window's light reaches the surface
    vec3 bounce;
    float ao;
    float visibility; // Of the sun
};

// A pixel as the lights see it
struct Surface {
    vec3 pos;
    vec3 n;      // Without the normal map; the half resolution terms were lit with it
    vec3 mapped; // With the normal map, and the footprint pressed into it
    vec3 v;      // Toward the eye
    bool bumpy;  // Has either
    Material mat;
};

// What local lights and lightning add to a pixel
struct LocalLight {
    vec3 diffuse;
    vec3 specular; // Before the specular strength setting
};

// Depth-aware tent filter of the half resolution terms over the 3x3 texels nearest the pixel, which also smooths their
// per-pixel noise. Half resolution pixel q was lit at full resolution pixel 2q.
Lighting UpsampleLighting(ivec2 p, float viewZ) {
    bool useBounce = uAoStrength > 0.0 || uBounceStrength > 0.0;
    ivec2 halfSize = textureSize(uLightTex, 0);
    vec2 center = vec2(p) * 0.5;
    ivec2 base = ivec2(floor(center + 0.5)) - 1;
    float depthScale = 1.0 / max(viewZ * 0.02, 1.0);
    vec4 lightSum = vec4(0.0);
    vec4 bounceSum = vec4(0.0);
    vec4 shadowSum = vec4(0.0);
    vec4 windowSum = vec4(0.0);
    float wSum = 0.0;
    for (int y = 0; y < 3; y++) {
        for (int x = 0; x < 3; x++) {
            ivec2 q = base + ivec2(x, y);
            vec2 tent = max(1.0 - abs(vec2(q) - center) * 0.5, 0.0);
            q = clamp(q, ivec2(0), halfSize - 1);
            vec4 light = texelFetch(uLightTex, q, 0);
            float dz = (light.a - viewZ) * depthScale;
            float closeness = 1.0 / (1.0 + dz * dz);
            float w = tent.x * tent.y * closeness * closeness;
            lightSum += light * w;
            if (uAnyPointShadow) {
                shadowSum += texelFetch(uPointShadowTex, q, 0) * w;
            }
            if (uWindowCount > 0) {
                windowSum += texelFetch(uWindowTex, q, 0) * w;
            }
            if (useBounce) {
                bounceSum += texelFetch(uBounceTex, q, 0) * w;
            }
            wSum += w;
        }
    }
    if (wSum < 1e-3) {
        // No neighbor at this depth (thin silhouettes): fall back to the nearest texel
        ivec2 q = clamp(p / 2, ivec2(0), halfSize - 1);
        lightSum = texelFetch(uLightTex, q, 0);
        shadowSum = texelFetch(uPointShadowTex, q, 0);
        windowSum = uWindowCount > 0 ? texelFetch(uWindowTex, q, 0) : vec4(0.0);
        bounceSum = texelFetch(uBounceTex, q, 0);
        wSum = 1.0;
    }
    Lighting l;
    l.lightning = lightSum.r / wSum;
    l.pointShadow = shadowSum / wSum;
    l.window = windowSum / wSum;
    l.bounce = useBounce ? bounceSum.rgb / wSum : vec3(0.0);
    l.ao = useBounce ? bounceSum.a / wSum : 1.0;
    l.visibility = lightSum.g / wSum;
    return l;
}

// Normal maps shade at full resolution, around the normal the half resolution terms were lit with. Local lights need
// that normal even without a map.
Surface SurfaceAt(ivec2 p, vec4 pos, GBufferTexel g, Footprint print, vec3 color, bool localLight) {
    Surface s;
    s.pos = pos.xyz;
    bool needsNormal = HasMaps(g) || print.cover > 0.0 || localLight || uDebugView == DEBUG_NORMALS;
    bool litModel;
    s.n = needsNormal ? SurfaceNormal(uSceneDepth, p, pos, litModel) : vec3(0.0, 1.0, 0.0);
    s.mapped = PressedInto(print, MappedNormal(g, s.n), s.n);
    s.v = normalize(uEye - pos.xyz);
    s.bumpy = g.normal.a > 0.0 || print.cover > 0.0;
    s.mat = MaterialFrom(g, p, color);
    return s;
}

// light already carries how squarely it lands on the unmapped surface; a normal map only scales it
void AddLocalLight(inout LocalLight local, Surface s, vec3 light, vec3 dir) {
    if (s.bumpy) {
        light *= NormalMapShade(s.mapped, s.n, dir);
    }
    local.diffuse += light;
    if (s.mat.valid) {
        local.specular += SpecularLobe(s.mapped, s.v, dir, s.mat.alpha, s.mat.f0) * light;
    }
}

// Each local light, and lightning, shades the pixel from its own direction, so each keeps its own highlight
LocalLight GatherLocalLight(Surface s, Lighting l) {
    LocalLight local = LocalLight(vec3(0.0), vec3(0.0));
    for (int i = 0; i < uPointCount; i++) {
        vec3 toLight = uPointPos[i] - s.pos;
        float distSq = dot(toLight, toLight);
        float falloff = PointFalloff(i, distSq);
        vec3 dir = toLight * inversesqrt(max(distSq, 1e-6));
        float nDotL = dot(s.n, dir);
        if (falloff <= 0.0 || nDotL <= 0.0) {
            continue;
        }
        int slot = uPointSlot[i];
        float visibility = slot >= 0 ? l.pointShadow[slot] : 1.0;
        AddLocalLight(local, s, uPointColor[i] * (PointBoost(falloff * min(nDotL, 1.0) * visibility) * uPointStrength),
                      dir);
    }
    if (l.lightning > 0.0) {
        AddLocalLight(local, s, uLightningLight * l.lightning, uLightningDir);
    }
    for (int i = 0; i < uWindowCount; i++) {
        float nDotL = dot(s.n, uWindowDir[i]);
        if (l.window[i] > 0.0 && nDotL > 0.0) {
            AddLocalLight(local, s, uWindowColor[i] * (l.window[i] * min(nDotL, 1.0)), uWindowDir[i]);
        }
    }
    if (uRoomSun > 0.5) {
        AddLocalLight(local, s, uLightColor * (l.visibility * max(dot(s.n, uLightDir), 0.0)), uLightDir);
    }
    return local;
}

// In a room the sun's highlights come with the rest of its light (GatherLocalLight)
vec3 SunSpecular(Surface s, Lighting l) {
    if (uHasSun < 0.5 || uRoomSun > 0.5) {
        return vec3(0.0);
    }
    return SpecularLobe(s.mapped, s.v, uLightDir, s.mat.alpha, s.mat.f0) * max(dot(s.mapped, uLightDir), 0.0) *
           uLightColor * l.visibility;
}

// The game's room lights, dimmed as Darkness dims what they light
vec3 RoomLightColor(int i) {
    return uRoomLightColor[i] * (1.0 - uDimming);
}

// How a mapped surface is shaded where no sky lights it: by the directions the game's room lights come from, as much
// as they add to the ambient light. ambientShade is what that alone makes of it.
float RoomShade(Surface s, float ambientShade) {
    float flatLight = Luma(uAmbientColor) + 1e-3;
    float mapped = flatLight * ambientShade;
    for (int i = 0; i < uRoomLightCount; i++) {
        float light = Luma(RoomLightColor(i)) * uRoomLight;
        flatLight += light;
        mapped += light * NormalMapShade(s.mapped, s.n, uRoomLightDir[i]);
    }
    return mapped / flatLight;
}

// Their highlights
vec3 RoomSpecular(Surface s) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uRoomLightCount; i++) {
        float nDotL = max(dot(s.mapped, uRoomLightDir[i]), 0.0);
        total += SpecularLobe(s.mapped, s.v, uRoomLightDir[i], s.mat.alpha, s.mat.f0) * nDotL * RoomLightColor(i);
    }
    return total * uRoomLight;
}

// What a lamp shines from glows: the bright parts of what the game drew close around a light that has a lamp, in the
// light's color. Its lampshade and chain, painted darker, don't.
vec3 LampGlow(vec3 pos, vec3 color) {
    const float LAMP_GAIN = 0.7;
    vec3 total = vec3(0.0);
    for (int i = 0; i < uPointCount; i++) {
        float dist = length(pos - uPointPos[i]);
        if (dist < uPointLamp[i]) {
            float inside = 1.0 - smoothstep(0.75, 1.0, dist / uPointLamp[i]);
            total += uPointColor[i] * inside;
        }
    }
    return total * color * smoothstep(0.3, 0.6, Peak(color)) * LAMP_GAIN * uPointStrength;
}

// Thin, translucent materials let sunlight through: they glow when it is behind them, and some of it reaches them in
// shadow
vec3 Subsurface(vec3 color, Material mat, Lighting l, vec3 v) {
    if (mat.sss <= 0.0 || uHasSun < 0.5) {
        return vec3(0.0);
    }
    float behind = pow(max(dot(-v, uLightDir), 0.0), 3.0);
    return color * uLightColor * mat.sss * (0.15 + 0.85 * behind) *
           mix(uRoomSun > 0.5 ? 0.0 : 0.35, 1.0, l.visibility);
}

vec3 DebugView(vec3 result, Lighting l, LocalLight local, vec3 mapped, vec3 pos, Material mat) {
    if (uDebugView == DEBUG_SHADOW) {
        return vec3(l.visibility);
    } else if (uDebugView == DEBUG_AO) {
        return vec3(l.ao);
    } else if (uDebugView == DEBUG_GI) {
        return l.bounce;
    } else if (uDebugView == DEBUG_NORMALS) {
        return mapped * 0.5 + 0.5;
    } else if (uDebugView == DEBUG_WORLD_POS) {
        return fract(pos / 100.0);
    } else if (uDebugView == DEBUG_POINT_LIGHTS) {
        return local.diffuse;
    } else if (uDebugView == DEBUG_MATERIALS) {
        // Smoothness in red, reflectance in green (full for metals), porosity or subsurface scattering in blue, and
        // emission in white
        vec3 view = vec3(mat.smoothness, mat.metal ? 1.0 : min(mat.f0.g * 5.0, 1.0), mat.porosity + mat.sss);
        return mat.valid ? view + mat.emission : vec3(0.0);
    }
    return result;
}

#ifdef LIGHT_SOURCES_VIEW
// Light Sources debug view: each local light in its own color, numbered by its place in the frame's list. A dot marks
// the point it shines from, solid when it casts shadows and a ring when it doesn't, seen through walls at half strength.
// A line on the ground and a faint shell show where its reach ends. Around a light that casts shadows, a box outlines
// the space too near it to cast them, and the surfaces inside the box are striped.
uniform vec3 uDebugLightColors[MAX_POINT_LIGHTS];
// What lies closer than this to each light along any axis casts no shadow from it
uniform float uPointShadowNear[MAX_POINT_LIGHTS];

// x = where a ray enters a sphere, y = where it leaves; y < x when it misses
vec2 RaySphere(vec3 origin, vec3 dir, vec3 center, float radius) {
    vec3 oc = origin - center;
    float b = dot(oc, dir);
    float h = b * b - dot(oc, oc) + radius * radius;
    if (h < 0.0) {
        return vec2(1.0, -1.0);
    }
    h = sqrt(h);
    return vec2(-b - h, -b + h);
}

// 1 on the edges of a box around center at a point on its surface, within `width` world units of one
float BoxEdge(vec3 p, vec3 center, float halfSize, float width) {
    vec3 nearFace = step(halfSize - width, abs(p - center));
    return step(2.0, nearFace.x + nearFace.y + nearFace.z);
}

// Coverage of a seven-segment digit in a cell spanning [0, 1] (x across, y up)
float SegmentDigit(vec2 q, int digit) {
    const int MASKS[10] = int[](0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F);
    const float W = 0.18;
    int mask = MASKS[clamp(digit, 0, 9)];
    // a (top), b (top right), c (bottom right), d (bottom), e (bottom left), f (top left), g (middle)
    const vec4 SEGMENTS[7] = vec4[](vec4(W, 1.0 - W, 1.0, 1.0), vec4(1.0 - W, 0.5, 1.0, 1.0),
                                    vec4(1.0 - W, 0.0, 1.0, 0.5), vec4(W, 0.0, 1.0 - W, W),
                                    vec4(0.0, 0.0, W, 0.5), vec4(0.0, 0.5, W, 1.0),
                                    vec4(W, 0.5 - W * 0.5, 1.0 - W, 0.5 + W * 0.5));
    float cover = 0.0;
    for (int i = 0; i < 7; i++) {
        vec4 r = SEGMENTS[i];
        bool inside = q.x >= r.x && q.y >= r.y && q.x <= r.z && q.y <= r.w;
        cover = max(cover, ((mask >> i) & 1) == 1 && inside ? 1.0 : 0.0);
    }
    return cover;
}

vec3 LightSourcesView(vec3 lit, float depth, vec4 pos) {
    vec2 frag = gl_FragCoord.xy;
    ViewRay ray = RayThrough(frag, depth);
    bool surface = !IsSky(depth);
    float pixelWorld = pos.w * 2.0 / uViewport.w; // About a pixel's width at the surface
    float uiScale = uViewport.w / 720.0;
    vec3 color = Luma(lit) * vec3(0.55);
    for (int i = 0; i < uPointCount; i++) {
        vec3 c = uDebugLightColors[i];
        vec3 center = uPointPos[i];
        bool shadows = uPointSlot[i] >= 0;

        if (surface) {
            vec3 fromLight = pos.xyz - center;
            // Where its reach ends on the ground
            float reachLine = abs(length(fromLight) - PointReach(i)) / (pixelWorld * 1.5);
            color = mix(color, c, (1.0 - smoothstep(0.5, 1.0, reachLine)) * 0.9);
            // Inside the box too near it to cast its shadows
            vec3 a = abs(fromLight);
            if (shadows && max(a.x, max(a.y, a.z)) < uPointShadowNear[i]) {
                float stripe = step(0.5, fract((frag.x + frag.y) / (10.0 * uiScale)));
                color = mix(color, c, 0.25 + 0.45 * stripe);
            }
        }

        // The shell of its reach, faint, brighter toward its outline
        vec2 shell = RaySphere(uEye, ray.dir, center, PointReach(i));
        for (int side = 0; side < 2; side++) {
            float t = side == 0 ? shell.x : shell.y;
            if (shell.y > shell.x && t > 0.0 && t < ray.dist) {
                vec3 n = normalize(uEye + ray.dir * t - center);
                color += c * pow(1.0 - abs(dot(n, ray.dir)), 3.0) * 0.25;
            }
        }

        // The outline of the box too near it to cast shadows, through walls at half strength
        if (shadows) {
            vec2 box = RayBox(uEye, ray.dir, center - uPointShadowNear[i], center + uPointShadowNear[i]);
            for (int side = 0; side < 2; side++) {
                float t = side == 0 ? box.x : box.y;
                if (box.y > box.x && t > 0.0) {
                    float width = max(t * 2.0 / uViewport.w, 0.3) * 1.5;
                    float edge = BoxEdge(uEye + ray.dir * t, center, uPointShadowNear[i], width);
                    color = mix(color, c, edge * (t < ray.dist ? 1.0 : 0.5));
                }
            }
        }

        // The point it shines from, a steady size on screen
        float eyeDist = length(center - uEye);
        float dotRadius = max(eyeDist * 0.012, 1.5);
        vec2 dotHit = RaySphere(uEye, ray.dir, center, dotRadius);
        if (dotHit.y > dotHit.x && dotHit.y > 0.0) {
            vec3 n = normalize(uEye + ray.dir * max(dotHit.x, 0.0) - center);
            float facing = abs(dot(n, ray.dir));
            float fill = shadows ? 1.0 : 1.0 - smoothstep(0.35, 0.55, facing);
            color = mix(color, c, fill * (dotHit.x < ray.dist ? 1.0 : 0.5));
        }

        // Its number beside the dot
        vec4 screen = Project(center);
        if (screen.w > 0.0) {
            vec2 cell = vec2(11.0, 18.0) * uiScale;
            vec3 side = normalize(cross(center - uEye, vec3(0.0, 1.0, 0.0)) + vec3(1e-4, 0.0, 0.0));
            float dotPixels = length(Project(center + side * dotRadius).xy - screen.xy);
            vec2 corner = screen.xy + vec2(dotPixels + 4.0 * uiScale, -cell.y * 0.5);
            vec2 q = (frag - corner) / cell;
            vec2 pad = vec2(0.35, 0.2);
            if (all(greaterThanEqual(q, -pad)) && all(lessThanEqual(q, 1.0 + pad))) {
                color = mix(color, vec3(0.0), 0.7);
                color = mix(color, c, SegmentDigit(q, i % 10));
            }
        }
    }
    return color;
}
#endif

// Soaks the surface's own color, and evens out its highlights with the film of water it is damp with, but not where it
// lies under water
void SoakSurface(inout vec3 color, inout Material mat, Wetness w, float under) {
    color = Soak(color, mat, w);
    mat.alpha *= mix(1.0, WET_ROUGHNESS, w.wet * (1.0 - under));
}

// The opaque world as seen from under water, where it lies in the water the eye is in. What lies past the water's
// surface shows through the surface drawn over it later, which carries the water in front of it.
vec3 InWaterSeen(vec3 color, float depth) {
    if (uUnderwater < 0.5) {
        return color;
    }
    ViewRay ray = RayThrough(gl_FragCoord.xy, depth);
    return WaterExit(ray.dir, ray.dist) < ray.dist ? color : ThroughWater(color, ray.dir, ray.dist);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 color = texelFetch(uSceneColor, p, 0).rgb;
    float depth = texelFetch(uSceneDepth, p, 0).r;
    outKept = vec4(0.0, CausticToKept(0.0), 0.0, 0.0);
    outWet = vec4(0.0);
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(color, 1.0);
        return;
    }
    if (IsSky(depth) && uDebugView == DEBUG_NONE) {
        fragColor = vec4(InWaterSeen(color, depth), 1.0);
        return;
    }

    vec4 pos = UnprojectDepth(vec2(p) + 0.5, depth);
    Lighting l = UpsampleLighting(p, pos.w);
    Footprint print = FootprintAt(p);
    l.visibility *= print.sun;

    // The light and the water change the surface, not the game's fog in front of it, which is put back at the end. What
    // they add of their own is dimmed by the fog as the surface is.
    float fogKeep = 1.0 - FogFactor(pos.xyz);
    vec3 fog = FogPart(color, 1.0 - fogKeep);
    color -= fog;

    // In shadow a surface keeps only its ambient share of the light
    vec3 total = uAmbientColor + uLightColor + vec3(1e-3);
    vec3 ambientShare = clamp(uAmbientColor / total, 0.0, 1.0);
    vec3 shadowTint = mix(vec3(1.0), ambientShare, uShadowStrength);
    vec3 lit = mix(shadowTint, vec3(1.0), uRoomSun > 0.5 ? 1.0 : l.visibility) * DarknessKept();

    GBufferTexel g = GBufferAt(p);
    bool windowLit = any(greaterThan(l.window, vec4(0.0))) || (uRoomSun > 0.5 && l.visibility > 0.0);
    Surface s = SurfaceAt(p, pos, g, print, color, uPointCount > 0 || l.lightning > 0.0 || windowLit);
    PackGround(print, color, s.mat);
    vec3 dry = color;
    if (uWetOn > 0.5 && !IsSky(depth)) {
        float under;
        Wetness w = WetnessAt(uSceneDepth, p, pos, under);
        SoakSurface(color, s.mat, w, under);
        outWet = vec4(w.wet, w.film, w.puddle, 0.0);
    }
    if (s.bumpy) {
        // Ambient light comes mostly from the sky above, so bumps facing up catch more of it; direct sun follows its
        // direction instead
        float ambientShade = clamp((0.6 + 0.4 * s.mapped.y) / (0.6 + 0.4 * s.n.y), 0.5, 1.5);
        bool sunShades = uHasSun > 0.5 && uRoomSun < 0.5;
        float sunShare = sunShades ? Luma(clamp(uLightColor / total, 0.0, 1.0)) * l.visibility : 0.0;
        float sunShade = uHasSun > 0.5 ? NormalMapShade(s.mapped, s.n, uLightDir) : 1.0;
        lit *= uRoomLightCount > 0 ? RoomShade(s, ambientShade) : mix(ambientShade, sunShade, sunShare);
    }
    // Under water, the waves focus the sun light into caustics
    float handedCaustic = 0.0;
    if (CausticsOn() && uHasSun > 0.5) {
        bool handed;
        float caustic = CausticLight(pos.xyz, s.n, handed) * l.visibility;
        if (handed) {
            handedCaustic = caustic * fogKeep;
        } else {
            lit *= max(1.0 + caustic, 0.0);
        }
    }
    LocalLight local = GatherLocalLight(s, l);

    float aoTerm = mix(1.0, l.ao, uAoStrength) * MappedAo(g) * print.open;
    // A polished metal has little diffuse color of its own; reflections stand in for it
    float diffuse = s.mat.metal ? mix(1.0, METAL_DIFFUSE, s.mat.smoothness) : 1.0;
    // The parts that glow keep their own color, whatever light reaches them and however wet they are; highlights still
    // land on top
    float glow = s.mat.emission;
    vec3 base = mix(color * lit * aoTerm * diffuse, dry, glow);
    vec3 specular = vec3(0.0);
    if (s.mat.valid) {
        specular = (SunSpecular(s, l) + RoomSpecular(s) + local.specular) * uSpecularStrength * aoTerm * fogKeep;
    }
    // Lamps and window panes glow of their own, on top of whatever light reaches them
    vec3 shining = LampGlow(pos.xyz, dry) + dry * WindowPanes(pos.xyz);
    vec3 added = color * local.diffuse * aoTerm * diffuse * (1.0 - glow) + specular + shining;
    // A float target keeps light brighter than white for the final pass to ease. Otherwise added light eases into
    // white here instead of clipping, so bright surfaces keep their texture and overlapping lights and highlights
    // don't flatten into a patch of one color.
    vec3 result = base + added + fog;
    if (uFloatTarget < 0.5) {
        result = Highlight(result, max(Peak(base + fog), LIGHT_KNEE));
    }
    vec3 indirect = l.bounce * (color + 0.05 * fogKeep) * uBounceStrength + Subsurface(color, s.mat, l, s.v) * aoTerm;
    indirect *= 1.0 - glow;
    result += indirect;
    float kept = Luma(dry * glow + specular + shining) / max(Luma(base + added + indirect), 1e-4);
    outKept = vec4(clamp(kept, 0.0, 1.0), CausticToKept(handedCaustic), 0.0, 0.0);
    if (uDebugView == DEBUG_NONE) {
        result = InWaterSeen(result, depth);
    }
#ifdef LIGHT_SOURCES_VIEW
    fragColor = vec4(LightSourcesView(result, depth, pos), 1.0);
#else
    fragColor = vec4(DebugView(result, l, local, s.mapped, pos.xyz, s.mat), 1.0);
#endif
}
)";

// The game's water boxes: rectangles of water up to a height, with the box a point lies under. Shared by the passes
// that read the water (kWater) and the grass, which grows under it at a density of its own.
static const char* kWaterBoxes = R"(
uniform int uNumWater;
uniform vec4 uWaterRect[16];
uniform float uWaterY[16];

// Whether xz lies within water box i's rectangle
bool InWaterRect(int i, vec2 xz) {
    vec4 r = uWaterRect[i];
    return xz.x >= r.x && xz.x <= r.z && xz.y >= r.y && xz.y <= r.w;
}

// The water box pos lies beneath, if any; -1 if none
int WaterAbove(vec3 pos) {
    for (int i = 0; i < 16; i++) {
        if (i >= uNumWater) {
            break;
        }
        if (pos.y < uWaterY[i] && InWaterRect(i, pos.xz)) {
            return i;
        }
    }
    return -1;
}
)";

// The water boxes' surfaces. The game draws its water over them without writing depth, so the depth buffer holds the
// ground beneath. Follows kWaterBoxes.
static const char* kPreludeWater = R"(
uniform float uWaveTime;     // Seconds the waves have moved, at Wave Speed
uniform vec2 uWaterWaves[16]; // How high each one's waves stand, in world units, and its longest wave's wavenumber
uniform float uCaustics;      // How strongly caustics show on the ground beneath the water, 0 for none
uniform float uCausticShore;  // World units of depth over which caustics grow from none at the waterline
// 1 when the lit opaque world leaves the caustics seen through the water from above to the water's surface, in its
// kept target
uniform float uCausticsHanded;
uniform float uClarity;       // World units of water a view sees through before the water's own color mostly hides it

const float CAUSTIC_STRENGTH = 1.6;
const float CAUSTIC_SHARPNESS = 9.0;
const float CAUSTIC_WAVES = 6.0;   // World units of wave height at which caustics shine fully; lower waves focus less

// The distance to the nearest of a layer of drifting points, and to the next nearest
vec2 Cells(vec2 p, float speed) {
    vec2 cell = floor(p);
    vec2 f = fract(p);
    vec2 d = vec2(8.0);
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 o = vec2(x, y);
            vec2 h = vec2(Hash12(cell + o), Hash12(cell + o + 17.31));
            float dist = length(o + 0.5 + 0.4 * sin(uWaveTime * speed + 2.0 * PI * h) - f);
            d = dist < d.x ? vec2(dist, d.x) : vec2(d.x, min(d.y, dist));
        }
    }
    return d;
}

// Light waves with the longest wavenumber k focus onto the ground beneath them: a bright web along the edges between
// cells, in two layers
float Caustics(vec2 xz, float k) {
    vec2 p = xz * k * 1.2;
    vec2 a = Cells(p, 1.1);
    vec2 b = Cells(p * 1.6 + vec2(3.1, 7.7), -0.8);
    return exp(-(a.y - a.x) * CAUSTIC_SHARPNESS) + 0.6 * exp(-(b.y - b.x) * CAUSTIC_SHARPNESS);
}

bool CausticsOn() {
    return uCaustics > 0.0 && uLightDir.y > 0.0;
}

// How strongly caustics show on ground at pos beneath water box i, before its facing and shadow: growing from none at
// the waterline over Shore Fade, weaker under lower waves
float CausticReach(int i, vec3 pos) {
    return uCaustics * smoothstep(0.0, max(uCausticShore, 1.0), uWaterY[i] - pos.y) *
           clamp(uWaterWaves[i].x / CAUSTIC_WAVES, 0.25, 1.0);
}

// How much ground facing n takes of the light the waves focus. Steep walls take little, as the light grazes them.
float CausticFacing(vec3 n) {
    return smoothstep(0.0, 0.3, dot(n, uLightDir)) * mix(0.05, 1.0, smoothstep(0.5, 0.9, n.y));
}

// The caustics' pattern beneath water box i, at full strength: brighter along their lines, a little dimmer between them
float CausticPattern(int i, vec3 pos) {
    // Followed back to the surface along the light, or a wall would show one line of it smeared all the way down
    vec2 slant = uLightDir.xz / max(uLightDir.y, 0.4) + vec2(0.35, 0.25);
    vec2 surface = pos.xz + slant * (uWaterY[i] - pos.y);
    return (Caustics(surface, uWaterWaves[i].y) - 0.3) * CAUSTIC_STRENGTH;
}

// Caustics on a surface under water, and whether the water's surface shows them instead: seen through it from above,
// they show as strong however much of the ground its color covers
float CausticLight(vec3 pos, vec3 n, out bool handed) {
    handed = false;
    if (!CausticsOn()) {
        return 0.0;
    }
    int i = WaterAbove(pos);
    if (i < 0) {
        return 0.0;
    }
    handed = uCausticsHanded > 0.5 && uEye.y >= uWaterY[i];
    float shine = CausticReach(i, pos) * CausticFacing(n);
    return shine < 0.01 ? 0.0 : CausticPattern(i, pos) * shine;
}

// Caustics as the kept target's 8 bits hold them, a change to the light of -1 to about 3. No change at all is a level
// they hold exactly.
const float CAUSTIC_KEPT_SCALE = 64.0 / 255.0;

float CausticToKept(float c) {
    return clamp((c + 1.0) * CAUSTIC_KEPT_SCALE, 0.0, 1.0);
}

float CausticFromKept(float kept) {
    return kept / CAUSTIC_KEPT_SCALE - 1.0;
}

// How far along a view ray the nearest water surface lies, if nearer than limit, and which one; limit and -1 if none.
// Water isn't seen from beneath.
float WaterDistance(vec3 dir, float limit, out int plane) {
    float best = limit;
    plane = -1;
    for (int i = 0; i < 16; i++) {
        if (i >= uNumWater) {
            break;
        }
        float y = uWaterY[i];
        if (uEye.y <= y || dir.y > -1e-4) {
            continue;
        }
        float t = (y - uEye.y) / dir.y;
        if (t > 0.0 && t < best && InWaterRect(i, (uEye + dir * t).xz)) {
            best = t;
            plane = i;
        }
    }
    return best;
}

// How far along a view ray from an eye under water it reaches the surface: 0 from an eye in the air, limit if the ray
// stays under water
float WaterExit(vec3 dir, float limit) {
    for (int i = 0; i < 16; i++) {
        if (i >= uNumWater) {
            break;
        }
        float y = uWaterY[i];
        if (uEye.y < y && InWaterRect(i, uEye.xz)) {
            return dir.y > 1e-4 ? min((y - uEye.y) / dir.y, limit) : limit;
        }
    }
    return 0.0;
}

// While the view under water is drawn (uUnderwater), the water the eye is in fades what lies in it toward its own color,
// the game's fog color under water, as the game's own fog there would: clear up close, so what you need to find shows
uniform float uUnderwater;
uniform vec3 uWaterColor;
uniform float uWaterHalfway;    // World units of water that hide half of what lies past them, in its clearest color
uniform float uWaterVisibility; // How much farther than the game's fog lets you see the fade reaches
uniform float uWaterFogMul;     // The scene's fog position, which the fade follows
uniform float uWaterFogOffset;

const float WATER_DEPTH_DIM = 0.3; // Of how quickly the water hides its clearest color, how quickly its light dims with depth

// The water box the eye is under, -1 if none
int EyeWater() {
    return WaterAbove(uEye);
}

// How quickly the water hides each color, per world unit
vec3 WaterExtinction() {
    vec3 shade = clamp(uWaterColor / max(Peak(uWaterColor), 1e-3), 0.25, 1.0);
    return vec3(0.6931 / max(uWaterHalfway, 1.0)) / shade;
}

// The light the water scatters toward the eye along dist of a ray from its surface. Its light dims with depth, so it
// glows darker looking down.
vec3 WaterGlow(vec3 dir, float dist) {
    vec3 sigma = WaterExtinction();
    float dim = min(sigma.r, min(sigma.g, sigma.b)) * WATER_DEPTH_DIM;
    vec3 rate = sigma - dim * dir.y;
    return uWaterColor * sigma / rate * (1.0 - exp(-rate * dist));
}

// What lies dist along a view ray, seen through the water the eye is in, as far as the ray stays in it
vec3 ThroughWater(vec3 color, vec3 dir, float dist) {
    if (uUnderwater < 0.5 || EyeWater() < 0) {
        return color;
    }
    float d = min(dist, WaterExit(dir, dist)) / uWaterVisibility;
    return mix(color, uWaterColor, GameFogAt(uEye + dir * d, uWaterFogMul, uWaterFogOffset));
}

const float NO_WATER = 1e6;
const float SHORE_DIP = 1.0;      // Ground less far under the water's level than this may be level with it
const float SHORE_SIDEWAYS = 0.5; // Past a water box's edge, the height each unit out counts as

// How far above the water a point lies, negative under it. Past a water box's edge the distance out counts as height
// too, so its shore runs on around the box. Huge with no water near. surfaceY is the height of the water it is told from.
float WaterHeightAt(vec3 pos, out float surfaceY) {
    float best = NO_WATER;
    surfaceY = -NO_WATER;
    for (int i = 0; i < 16; i++) {
        if (i >= uNumWater) {
            break;
        }
        vec4 r = uWaterRect[i];
        float outside = length(max(max(r.xy - pos.xz, pos.xz - r.zw), 0.0));
        float height = pos.y - uWaterY[i];
        if (outside <= 0.0 && height < 0.0) {
            surfaceY = uWaterY[i];
            return height;
        }
        float over = max(height, 0.0) + outside * SHORE_SIDEWAYS;
        if (over < best) {
            best = over;
            surfaceY = uWaterY[i];
        }
    }
    return best;
}

float WaterHeightAt(vec3 pos) {
    float surfaceY;
    return WaterHeightAt(pos, surfaceY);
}
)";

// Screen-space reflections through the opaque scene, and the rings rain spreads over standing water. Needs kCore.
static const char* kPreludeTrace = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uOpaqueDepth;
uniform float uRain;

const float MAX_REFLECTION_LOD = 6.0; // Blurriest level of the scene copy that glossy reflections read
const float RIPPLE_SLOPE = 0.35;      // How steeply raindrops' rings tilt standing water
const float NO_FLOOR = -1e9;
const float TRACE_FIRST_STEP = 8.0;
const float TRACE_STEP_GROWTH = 1.12;
const float SIDE_REACH = 0.1; // Of the screen's width, how far past its sides reflections read its edge column

// How far from the eye the opaque scene at the framebuffer pixel pix lies
float TraceDepthAt(vec2 pix) {
    ivec2 q = clamp(ivec2(pix), ivec2(0), ivec2(uTexSize) - 1);
    float d = texelFetch(uOpaqueDepth, q, 0).r;
    return IsSky(d) ? NO_SURFACE : LinearDepth(vec2(q) + 0.5, d);
}

// Whether a reflection can still see uv, 0 to 1 across the screen: within its height and no farther past its sides
// than SIDE_REACH, where the edge column stands in for the world just beyond it
bool WithinReach(vec2 uv) {
    return uv.y >= 0.0 && uv.y <= 1.0 && uv.x >= -SIDE_REACH && uv.x <= 1.0 + SIDE_REACH;
}

// How much of what a reflection finds at uv to keep: fading toward the top and bottom, past which nothing is known, and
// past the sides. A level view's reflections stay in their own column, so the sides themselves are seen.
float ScreenEdgeFade(vec2 uv) {
    float vertical = smoothstep(0.0, 0.1, uv.y) * smoothstep(0.0, 0.1, 1.0 - uv.y);
    return vertical * (1.0 - smoothstep(0.0, SIDE_REACH, max(-uv.x, uv.x - 1.0)));
}

// Whether a traced point projected to sp is still in reach
bool TraceOnScreen(vec4 sp) {
    return sp.w > 0.0 && WithinReach(sp.xy / uTexSize);
}

// Whether a ray's step of stepLen ending at sp went behind the scene, but not so far behind that it passed under
// something else
bool TraceBehind(vec4 sp, float stepLen) {
    float diff = sp.w - TraceDepthAt(sp.xy);
    return diff > 0.0 && diff < stepLen * 2.0 + 20.0;
}

// Binary refine between the last miss and the hit behind the scene
vec3 TraceRefine(vec3 miss, vec3 hit) {
    for (int j = 0; j < 5; j++) {
        vec3 m = (miss + hit) * 0.5;
        vec4 mp = Project(m);
        if (mp.w > TraceDepthAt(mp.xy)) {
            hit = m;
        } else {
            miss = m;
        }
    }
    return hit;
}

// Rings spreading from raindrops: each grid cell holds one drop at a time, at its own phase, more often in heavier rain
vec2 RippleSlope(vec2 xz) {
    const float CELL = 16.0;
    vec2 cell = floor(xz / CELL);
    vec2 slope = vec2(0.0);
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 c = cell + vec2(x, y);
            float phase = Hash12(c * 1.37 + 4.1);
            float cycle = uTime * 1.1 + phase * 9.0;
            float t = fract(cycle);
            if (Hash12(c + floor(cycle) * 7.31) > uRain) {
                continue;
            }
            vec2 center = (c + 0.2 + 0.6 * vec2(Hash12(c + floor(cycle)), Hash12(c.yx + floor(cycle) + 5.0))) * CELL;
            vec2 d = xz - center;
            float dist = max(length(d), 1e-3);
            float k = (dist - t * CELL * 1.3) * 1.4;
            if (abs(k) < PI) {
                float fade = (1.0 - t) * (1.0 - t);
                slope += d / dist * sin(k) * (0.5 + 0.5 * cos(k)) * fade;
            }
        }
    }
    return slope;
}

// Screen-space reflection ray march. A spread above 0 is a glossy reflection, which blurs what it sees more the farther
// it travels, by reading smaller mip levels of the scene. The scene below floorY can't be reflected: it lies under water
// the ray leaves from.
vec3 TraceReflection(vec3 origin, vec3 dir, int steps, float spread, float floorY, out float hit) {
    hit = 0.0;
    float stepLen = TRACE_FIRST_STEP;
    vec3 prev = origin;
    vec3 pos = origin;
    for (int i = 0; i < steps; i++) {
        pos += dir * stepLen;
        stepLen *= TRACE_STEP_GROWTH;
        vec4 sp = Project(pos);
        if (!TraceOnScreen(sp)) {
            break;
        }
        if (pos.y > floorY && TraceBehind(sp, stepLen)) {
            vec3 b = TraceRefine(prev, pos);
            vec4 hp = Project(b);
            vec2 uv = hp.xy / uTexSize;
            hit = ScreenEdgeFade(uv);
            uv = clamp(uv, vec2(0.0), vec2(1.0));
            if (spread > 0.0) {
                float coneRadius = length(b - origin) * spread;
                vec3 toHit = normalize(b - uEye);
                vec3 side = normalize(cross(toHit, abs(toHit.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
                float pixels = length(Project(b + side * coneRadius).xy - hp.xy);
                return textureLod(uSceneColor, uv, min(log2(max(pixels, 1.0)), MAX_REFLECTION_LOD)).rgb;
            }
            return texelFetch(uSceneColor, ClampPixel(ivec2(hp.xy)), 0).rgb;
        }
        prev = pos;
    }
    return vec3(0.0);
}
)";

// World stage, pass 1: material and wet reflections, and the half resolution fog laid over them
static const char* kWorldFs = R"(
uniform sampler2D uSceneDepth;
// r = the scene's depth with mostly opaque translucent surfaces in it, which the fog measured to; g = the share of what
// lies behind the waterfalls that shows
uniform sampler2D uFrontDepth;
uniform float uShownValid; // Whether it has the share, which only scenes with waterfalls do
uniform sampler2D uFogTex;
uniform sampler2D uFallMist; // Half resolution: the mist where waterfalls land, premultiplied
uniform float uFallMistOn;
uniform sampler2D uKept;  // r = share of the light the opaque stage added on top of the surface: highlights and glow
uniform float uKeptValid;
uniform float uFogOn;
uniform float uInlineHalo; // Halos drawn here when there is no fog pass to carry them
uniform float uMaterialsOn;
uniform sampler2D uWet; // How wet the opaque stage found and darkened each surface: r = wet, g = film, b = puddle
uniform float uWetOn;

out vec4 fragColor;

const int SURFACE_TRACE_STEPS = 28;
const float MIN_TRACED_REFLECTION = 0.08; // Fainter reflections only show the sky
const float MIN_SMOOTHNESS = 0.35; // Materials no smoother than this reflect nothing

// Uneven ground under a thin film of water, so its reflection breaks up instead of mirroring
vec2 FilmSlope(vec2 xz) {
    vec2 p = xz / 14.0;
    float h = ValueNoise(p);
    return vec2(ValueNoise(p + vec2(0.1, 0.0)) - h, ValueNoise(p + vec2(0.0, 0.1)) - h) * 10.0;
}

// The opaque surface a pixel shows, with its texture pack maps
struct Surface {
    vec3 pos;
    vec3 n;      // Without the normal map
    vec3 mapped; // With it
    Material mat;
    float fogKeep;
};

// Whether the opaque surface at pos shows, not behind a translucent one
bool SurfaceShows(ivec2 p, vec4 pos) {
    return LinearDepth(vec2(p) + 0.5, texelFetch(uSceneDepth, p, 0).r) >= pos.w - 2.0;
}

// Whether something wrote its depth in front of the opaque surface, however near it: the water's surface does
bool DepthDrawnOver(ivec2 p) {
    return texelFetch(uSceneDepth, p, 0).r < texelFetch(uOpaqueDepth, p, 0).r;
}

// A model's smooth normals turn away from the view before its few faces do, where they would mirror what lies behind it.
// Turned back until they face the view at least this much.
vec3 TowardView(vec3 n, vec3 v) {
    const float MIN_FACING = 0.35;
    float facing = dot(n, v);
    return facing < MIN_FACING ? normalize(n + v * (MIN_FACING - facing)) : n;
}

Surface SurfaceAt(ivec2 p, vec4 pos, GBufferTexel g, vec3 color) {
    Surface s;
    s.pos = pos.xyz;
    // Lit models reflect by their own normals, as they are lit: those from depth show every face and are wrong here and
    // there along the edges between them, which glossy materials show as bright specks
    bool litModel;
    s.n = HasMaps(g) ? TowardView(SurfaceNormal(uOpaqueDepth, p, pos, litModel), normalize(uEye - pos.xyz))
                     : ReconstructNormal(uOpaqueDepth, p, pos);
    s.mapped = MappedNormal(g, s.n);
    s.fogKeep = 1.0 - FogFactor(pos.xyz);
    s.mat = MaterialFrom(g, p, color - FogPart(color, 1.0 - s.fogKeep)); // Metals take their hue from it
    return s;
}

)" // MSVC caps a single string literal at about 16 KB
                              R"(// One layer of reflection over a surface
struct Reflection {
    vec3 amount; // How much of the surface it replaces
    vec3 n;
    vec3 dir;
    float spread;  // Of a glossy reflection, 0 for a mirror
    vec3 fallback; // What it shows where the scene can't be traced
    bool trace;
    float keep; // Share of the surface's light that stays on top of the reflection: its highlights and glow
};

Reflection NoReflection() {
    return Reflection(vec3(0.0), vec3(0.0, 1.0, 0.0), vec3(0.0, 1.0, 0.0), 0.0, vec3(0.0), false, 0.0);
}

// Smooth and metal surfaces from material maps reflect the scene and sky; rougher ones scatter the reflection
Reflection MaterialReflection(Surface s, vec3 color, vec3 viewDir, float kept) {
    Reflection r = NoReflection();
    // From the roughness after anti-aliasing, so detail too fine to resolve fades the reflection out
    float sharpness = smoothstep(MIN_SMOOTHNESS, 0.75, 1.0 - sqrt(s.mat.alpha)) * uSpecularStrength;
    if (!s.mat.valid || sharpness <= 0.0) {
        return r;
    }
    r.keep = kept;
    r.n = s.mapped;
    r.dir = reflect(viewDir, r.n);
    r.spread = s.mat.alpha;
    vec3 grazing = max(vec3(1.0 - s.mat.alpha), s.mat.f0);
    vec3 fresnel = s.mat.f0 + (grazing - s.mat.f0) * FresnelWeight(dot(-viewDir, r.n));
    r.amount = clamp(fresnel * sharpness, 0.0, 1.0);
    // Off screen, rays toward the horizon would see more of the town than the sky, which the surface's own color
    // stands in for: what is left of it under what stays on top, so a ray missing or hitting leaves highlights alike.
    // It has a metal's color already, so it is taken out of the reflection's. Indoors no ray sees the sky.
    vec3 own = color * (1.0 - kept) * Peak(r.amount) / max(r.amount, 1e-4);
    r.fallback = uOpenSky > 0.5 ? mix(own, SkyColor(r.dir), smoothstep(0.0, 0.5, r.dir.y)) : own;
    // What a ray heading back toward the camera would see is off screen, so those fall back too
    float facing = smoothstep(-0.7, -0.3, dot(r.dir, viewDir));
    r.trace = max(r.amount.r, max(r.amount.g, r.amount.b)) > 0.05 && facing > 0.0;
    return r;
}

// The water on a wet surface mirrors the scene. Puddles lie level and ripple; the film follows the bumps of the
// ground beneath it. Merely damp surfaces keep only a faint glancing sheen, stronger on dense materials.
Reflection WetReflection(Surface s, Wetness w, vec3 viewDir) {
    Reflection r = NoReflection();
    vec2 slope = w.puddle > 0.0 ? RippleSlope(s.pos.xz) * RIPPLE_SLOPE * w.puddle : vec2(0.0);
    if (w.film > 0.0 || w.puddle > 0.0) {
        slope += FilmSlope(s.pos.xz) * 0.12 * (1.0 - w.puddle);
    }
    r.n = normalize(mix(s.mapped, vec3(0.0, 1.0, 0.0), w.puddle) + vec3(-slope.x, 0.0, -slope.y));
    float fresnel = 0.02 + 0.98 * FresnelWeight(dot(-viewDir, r.n));
    float sheen = s.mat.valid ? mix(3.0, 0.7, s.mat.porosity) : 1.0;
    float amount = max(fresnel * 0.08 * sheen * w.wet,
                       max(mix(0.05, 0.55, fresnel) * w.film, mix(0.4, 1.0, fresnel) * 0.9 * w.puddle));
    r.amount = vec3(amount);
    r.dir = reflect(viewDir, r.n);
    r.dir.y = abs(r.dir.y);
    r.fallback = SkyColor(r.dir);
    r.trace = amount > MIN_TRACED_REFLECTION;
    return r;
}

// color is the surface's own, dimmed by the fog in front of it, which dims what it reflects too. A metal reflects in
// its color, but gives up all of its own alike: what it reflects least would show as the opposite color, gold as teal.
vec3 Reflect(vec3 color, Reflection r, vec3 traced, float hit, float fogKeep) {
    vec3 seen = mix(r.fallback, traced, hit) * fogKeep;
    return color * (1.0 - Peak(r.amount) * (1.0 - r.keep)) + seen * r.amount;
}

// Whether the ground at p is under water, whose surface reflects over it in its place. Ground level with the water,
// which rounding puts over or under it from one view to the next, is only where the surface is drawn over it, and a
// shore like any other elsewhere.
bool IsSubmerged(ivec2 p, float waterHeight) {
    return waterHeight < -SHORE_DIP || (waterHeight < 0.0 && DepthDrawnOver(p));
}

// Material reflections, then the water's on top. Only one of them is traced through the scene: the water where it is
// strong enough to see, since it covers the material under it.
vec3 ApplyReflections(vec3 color, ivec2 p, Surface s, Wetness w, vec3 viewDir) {
    bool materials = uMaterialsOn > 0.5 && uDebugView == DEBUG_NONE;
    float kept = uKeptValid > 0.5 ? texelFetch(uKept, p, 0).r : s.mat.emission;
    vec3 fog = FogPart(color, 1.0 - s.fogKeep);
    vec3 own = color - fog;
    Reflection material = materials ? MaterialReflection(s, own / max(s.fogKeep, 1e-3), viewDir, kept) : NoReflection();
    Reflection water = NoReflection();
    if (w.wet > 0.002) {
        water = WetReflection(s, w, viewDir);
        water.keep = kept;
    }
    material.trace = material.trace && !water.trace;

    float hit = 0.0;
    vec3 traced = vec3(0.0);
    if (water.trace) {
        traced = TraceReflection(s.pos + water.n * 2.0, water.dir, SURFACE_TRACE_STEPS, 0.0, NO_FLOOR, hit);
    } else if (material.trace) {
        traced = TraceReflection(s.pos + material.n * 2.0, material.dir, SURFACE_TRACE_STEPS, material.spread, NO_FLOOR,
                                 hit);
        hit *= smoothstep(-0.7, -0.3, dot(material.dir, viewDir));
    }

    vec3 result = Reflect(own, material, traced, material.trace ? hit : 0.0, s.fogKeep);
    if (w.wet > 0.002) {
        result = Reflect(result, water, traced, water.trace ? hit : 0.0, s.fogKeep);
    }
    return result + fog;
}

// The share of the opaque surface at p that shows through the waterfalls in front of it, which were drawn over it already
float ShownThroughFalls(ivec2 p) {
    return uShownValid > 0.5 ? texelFetch(uFrontDepth, p, 0).g : 1.0;
}

// How wet the opaque stage found the surface at p, which it darkened for that already
Wetness KeptWetness(ivec2 p) {
    if (uWetOn < 0.5) {
        return Dry();
    }
    vec3 w = texelFetch(uWet, p, 0).rgb;
    return Wetness(w.r, w.g, w.b);
}

// Material maps and the water on wet surfaces reflect
vec3 ApplySurface(vec3 color, ivec2 p, vec3 viewDir) {
    GBufferTexel g = GBufferAt(p);
    Wetness w = KeptWetness(p);
    bool reflects = uMaterialsOn > 0.5 && g.material.a > 0.0 && g.material.r > MIN_SMOOTHNESS;
    if (w.wet <= 0.002 && !reflects && uDebugView != DEBUG_WETNESS) {
        return color;
    }
    float depth = texelFetch(uOpaqueDepth, p, 0).r;
    vec4 pos = UnprojectDepth(vec2(p) + 0.5, FiniteDepth(depth));
    if (IsSky(depth) || !SurfaceShows(p, pos)) {
        return uDebugView == DEBUG_WETNESS ? vec3(0.0) : color;
    }
    if (uDebugView == DEBUG_WETNESS) {
        return vec3(w.wet, w.puddle, w.film);
    }
    if (IsSubmerged(p, WaterHeightAt(pos.xyz))) {
        return color;
    }
    return ApplyReflections(color, p, SurfaceAt(p, pos, g, color), w, viewDir);
}

// Depth-aware upsample of the half resolution fog or mist, so it doesn't bleed across silhouettes. Both measured to the
// front depth, which holds translucent surfaces the scene's depth may not.
vec4 Upsampled(sampler2D halfRes, ivec2 p) {
    float z = PosAt(uFrontDepth, p).w;
    ivec2 halfSize = textureSize(halfRes, 0);
    vec2 f = vec2(p) * 0.5;
    ivec2 base = ivec2(floor(f));
    vec2 t = fract(f);
    vec4 sum = vec4(0.0);
    float wSum = 0.0;
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 2; x++) {
            ivec2 q = clamp(base + ivec2(x, y), ivec2(0), halfSize - 1);
            ivec2 full = min(q * 2, ivec2(uTexSize) - 1);
            float zq = LinearDepth(vec2(full) + 0.5, texelFetch(uFrontDepth, full, 0).r);
            float bilinear = (x == 0 ? 1.0 - t.x : t.x) * (y == 0 ? 1.0 - t.y : t.y);
            float w = bilinear * exp(-abs(zq - z) / max(z * 0.03, 1.0)) + 1e-5;
            sum += texelFetch(halfRes, q, 0) * w;
            wSum += w;
        }
    }
    return sum / wSum;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 color = texelFetch(uSceneColor, p, 0).rgb;
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(color, 1.0);
        return;
    }
    ViewRay ray = RayThrough(vec2(p) + 0.5, texelFetch(uOpaqueDepth, p, 0).r);

    if (uMaterialsOn > 0.5 || uWetOn > 0.5) {
        float shown = ShownThroughFalls(p);
        color = shown > 0.01 ? mix(color, ApplySurface(color, p, ray.dir), shown) : color;
    }
    if (uFogOn > 0.5) {
        vec4 fog = Upsampled(uFogTex, p);
        color = uDebugView == DEBUG_FOG ? fog.rgb + vec3(0.0, 0.0, 1.0 - fog.a) : color * fog.a + fog.rgb;
    }
    if (uInlineHalo > 0.0) {
        ViewRay front = RayThrough(vec2(p) + 0.5, texelFetch(uFrontDepth, p, 0).r);
        color += Halos(front.dir, front.dist) * uInlineHalo;
    }
    if (uFallMistOn > 0.5 && textureLod(uFallMist, (vec2(p) + 0.5) / uTexSize, 0.0).a > 0.0) {
        vec4 mist = Upsampled(uFallMist, p);
        color = color * (1.0 - mist.a) + mist.rgb;
    }
    fragColor = vec4(color, 1.0);
}
)";

// Something drawn over a world that already has all of its air, seen through the air before it: it takes the share that
// lies before it, as if the air were even along the way.
static const char* kThroughAir = R"(
uniform sampler2D uFogTex; // The haze, mist and ground cover the world is seen through, at half resolution
uniform float uAirOn;

const float AIR_REACH = 10000.0; // The air is no thicker toward what lies farther than this

// How far along the air toward what stands behind it, behind away, something dist away is
float AirShare(float dist, float behind) {
    return clamp(dist / max(min(behind, AIR_REACH), 1.0), 0.0, 1.0);
}

// Share of the light of something in the air that shows through what lies before it. p: the pixel of uFogTex.
float ShownThroughAir(ivec2 p, float dist, float behind) {
    return uAirOn > 0.5 ? pow(texelFetch(uFogTex, p, 0).a, AirShare(dist, behind)) : 1.0;
}

// p: the pixel of uFogTex; behind: how far off what stands behind it is
vec3 ThroughAir(vec3 light, ivec2 p, float dist, float behind) {
    if (uAirOn < 0.5) {
        return light;
    }
    vec4 air = texelFetch(uFogTex, p, 0);
    float share = AirShare(dist, behind);
    float shows = pow(air.a, share);
    return light * shows + air.rgb * (air.a < 0.999 ? (1.0 - shows) / (1.0 - air.a) : share);
}
)";

// World stage, pass 2: depth of field (background and foreground blur around the focus distance)
static const char* kDofFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uSceneDepth;
uniform float uFocusDistance;
uniform float uFocusRange;
uniform float uMaxRadius;

out vec4 fragColor;

float CocAt(ivec2 q) {
    float d = texelFetch(uSceneDepth, q, 0).r;
    float z = IsSky(d) ? 1e6 : LinearDepth(vec2(q) + 0.5, d);
    float diff = abs(z - uFocusDistance);
    return smoothstep(uFocusRange * 0.5, uFocusRange * 4.0, diff) * uMaxRadius;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    float coc = CocAt(p);
    vec3 center = texelFetch(uSceneColor, p, 0).rgb;
    if (coc < 0.5 || OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(center, 1.0);
        return;
    }

    // Taps spiral outward by the golden angle from a start that differs per pixel
    const int TAPS = 32;
    vec3 sum = center;
    float wSum = 1.0;
    mat2 turn = Rotation(GOLDEN_ANGLE);
    vec2 dir = Rotation(InterleavedGradientNoise(gl_FragCoord.xy) * 2.0 * PI) * vec2(1.0, 0.0);
    ivec2 lo = ivec2(uViewport.xy);
    ivec2 hi = ivec2(uViewport.xy + uViewport.zw) - 1;
    for (int i = 1; i < TAPS; i++) {
        dir = turn * dir;
        float r = sqrt(float(i) / float(TAPS)) * coc;
        ivec2 q = clamp(p + ivec2(dir * r), lo, hi);
        // Only taps that are themselves blurred this much may spread, so sharp subjects don't bleed
        float w = smoothstep(r * 0.6, r, CocAt(q));
        sum += texelFetch(uSceneColor, q, 0).rgb * w;
        wSum += w;
    }
    fragColor = vec4(sum / wSum, 1.0);
}
)";

// The light past the threshold, which the image can carry above white. Its brightest pixels are capped, so a lone
// glint can't flash a wide glow.
static const char* kBloomPrefilterFs = R"(
in vec2 vUv;
uniform sampler2D uSource;
uniform float uThreshold;
out vec4 fragColor;
const float MAX_LUMA = 6.0;
void main() {
    vec3 c = texture(uSource, vUv).rgb;
    float l = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c *= min(1.0, MAX_LUMA / max(l, 1e-4));
    l = min(l, MAX_LUMA);
    // Light eases into the glow over a band around the threshold, as wide as a fifth of it
    float knee = max(uThreshold, 0.05) * 0.2;
    float soft = clamp(l - uThreshold + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 1e-4);
    float contrib = max(soft, l - uThreshold) / max(l, 1e-4);
    fragColor = vec4(c * contrib, 1.0);
}
)";

static const char* kBloomDownFs = R"(
in vec2 vUv;
uniform sampler2D uSource;
out vec4 fragColor;
void main() {
    vec2 t = 1.0 / vec2(textureSize(uSource, 0));
    vec3 c = texture(uSource, vUv).rgb * 4.0;
    c += texture(uSource, vUv + vec2(-t.x, -t.y)).rgb;
    c += texture(uSource, vUv + vec2(t.x, -t.y)).rgb;
    c += texture(uSource, vUv + vec2(-t.x, t.y)).rgb;
    c += texture(uSource, vUv + vec2(t.x, t.y)).rgb;
    fragColor = vec4(c / 8.0, 1.0);
}
)";

static const char* kBloomUpFs = R"(
in vec2 vUv;
uniform sampler2D uSource;
out vec4 fragColor;
void main() {
    vec2 t = 1.0 / vec2(textureSize(uSource, 0));
    vec3 c = texture(uSource, vUv).rgb * 4.0;
    c += texture(uSource, vUv + vec2(-t.x, 0.0)).rgb * 2.0;
    c += texture(uSource, vUv + vec2(t.x, 0.0)).rgb * 2.0;
    c += texture(uSource, vUv + vec2(0.0, -t.y)).rgb * 2.0;
    c += texture(uSource, vUv + vec2(0.0, t.y)).rgb * 2.0;
    c += texture(uSource, vUv + vec2(-t.x, -t.y)).rgb;
    c += texture(uSource, vUv + vec2(t.x, -t.y)).rgb;
    c += texture(uSource, vUv + vec2(-t.x, t.y)).rgb;
    c += texture(uSource, vUv + vec2(t.x, t.y)).rgb;
    fragColor = vec4(c / 16.0, 1.0);
}
)";

// The image as each of the last passes writes it. Only the one drawing into the game framebuffer dithers, so that
// FXAA and sharpening work on the image without its noise.
static const char* kPreludeOutput = R"(
uniform float uLastPass;    // The target is the game framebuffer
uniform float uFloatTarget; // ...which is R11F_G11F_B10F
uniform float uRoundsDown;  // The GPU rounds down when it writes that format

// R11F_G11F_B10F's step at each channel's value: 6 mantissa bits for red and green, 5 for blue
vec3 FloatStep(vec3 c) {
    return exp2(floor(log2(max(c, vec3(1.0 / 16384.0)))) - vec3(6.0, 6.0, 5.0));
}

// Noise a step wide breaks up banding where the target stores the image, and after it on the 8-bit display. A target
// that rounds down lost half a step on average when the scene was drawn into it, and loses another half here.
vec3 Dither(vec3 c, float noise) {
    vec3 step = vec3(1.0 / 255.0);
    vec3 lost = vec3(0.0);
    if (uFloatTarget > 0.5) {
        step = max(FloatStep(c), step);
        lost = FloatStep(c) * uRoundsDown;
    }
    return c + (noise - 0.5) * step + lost;
}

vec3 Output(vec3 c) {
    return uLastPass > 0.5 ? Dither(c, Hash12(gl_FragCoord.xy + float(uFrame % 64))) : c;
}
)";

// World stage, final pass: bloom, grading, vignette, written back into the game framebuffer
static const char* kFinalFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uBloom;
uniform float uBloomOn;
uniform float uBloomStrength;
uniform float uGradingOn;
uniform float uExposure;
uniform float uContrast;
uniform float uSaturation;
uniform float uWarmth;
uniform float uVignetteOn;
uniform float uVignetteStrength;
uniform float uHighlightKnee; // Where the image starts easing into white, 0 when it can't pass white
uniform sampler2D uShadowRaw;

out vec4 fragColor;

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 c = texelFetch(uSceneColor, p, 0).rgb;
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(c, 1.0);
        return;
    }
#ifdef HEAT_SHIMMER
    c = textureLod(uSceneColor, ThroughHeat(ThroughFlameHeat(gl_FragCoord.xy)) / uTexSize, 0.0).rgb;
#endif
    vec2 uv = (gl_FragCoord.xy - uViewport.xy) / uViewport.zw;

    if (uBloomOn > 0.5) {
        c += texture(uBloom, gl_FragCoord.xy / uTexSize).rgb * uBloomStrength;
    }

    if (uGradingOn > 0.5) {
        c *= uExposure;
        c *= vec3(1.0 + uWarmth * 0.08, 1.0, 1.0 - uWarmth * 0.08);
        float l = Luma(c);
        c = mix(vec3(l), c, uSaturation);
        // Contrast around mid grey. The image is already gamma encoded, as the N64 drew it.
        c = max((c - 0.5) * uContrast + 0.5, 0.0);
    }

    // Light brighter than white, from the lighting, grading or bloom, eases into it here, after exposure
    if (uHighlightKnee > 0.0) {
        c = Highlight(c, uHighlightKnee);
    }

    if (uVignetteOn > 0.5) {
        vec2 d = (uv - 0.5) * vec2(uViewport.z / uViewport.w, 1.0);
        c *= 1.0 - uVignetteStrength * smoothstep(0.35, 1.1, length(d) * 1.2);
    }

    if (uDebugView == DEBUG_SHADOW_MAP) {
        vec2 inset = (gl_FragCoord.xy - uViewport.xy) / (uViewport.w * 0.45) * vec2(0.5, 1.0);
        if (inset.x < 1.0 && inset.y < 1.0) {
            c = vec3(pow(texture(uShadowRaw, inset).r, 8.0));
        }
    }

    fragColor = vec4(Output(c), 1.0);
}
)";

} // namespace Fast::PostFxShaders
