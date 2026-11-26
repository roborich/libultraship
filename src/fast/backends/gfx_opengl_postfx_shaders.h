#pragma once

// Built-in GLSL for the experimental post-fx passes. Each fragment body is appended to kPostFxCommon.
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

static const char* kShadowVs = R"(
in vec3 aPos;
uniform mat4 uLightViewProj;
void main() {
    gl_Position = uLightViewProj * vec4(aPos, 1.0);
}
)";

static const char* kShadowFs = R"(
out vec4 fragColor;
void main() {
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
void main() {
    vUv = aUv;
    vClamp = aClamp;
    gl_Position = uLightViewProj * vec4(aPos, 1.0);
}
)";

static const char* kShadowCutoutFs = R"(
in vec2 vUv;
in vec2 vClamp;
uniform sampler2D uTex;
out vec4 fragColor;
void main() {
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

static const char* kPostFxCommon = R"(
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

// Two shadow cascades side by side in one atlas: [0] near and detailed, [1] far and coarse
uniform mat4 uLightViewProj[2];
uniform vec3 uLightDir;
uniform vec3 uLightColor;
uniform vec3 uAmbientColor;
uniform float uHasSun;
uniform float uShadowSoftness;
uniform float uShadowTexel[2];

// Two orthographic depth views side by side: [0] straight down, for where rain reaches, [1] from the lightning
uniform sampler2DShadow uSkyMap;
uniform mat4 uSkyViewProj[2];
uniform float uRainMapValid;
uniform vec3 uLightningDir;
uniform float uLightningFlash; // 0 when no strike is lighting the scene

// Local lights (torches, flames, fairies) with the game's falloff, color * (1 - (d / r)^2)
const int MAX_POINT_LIGHTS = 8;
uniform int uPointCount;
uniform vec3 uPointPos[MAX_POINT_LIGHTS];
uniform vec3 uPointColor[MAX_POINT_LIGHTS];
uniform float uPointRadius[MAX_POINT_LIGHTS];

const float PI = 3.14159265;

vec3 Unproject(vec2 fragCoord, float depth) {
    vec2 ndc = (fragCoord - uViewport.xy) / uViewport.zw * 2.0 - 1.0;
    vec4 w = uClipToWorld * vec4(ndc, depth * 2.0 - 1.0, 1.0);
    return w.xyz / w.w;
}

// xy = framebuffer pixel, z = depth [0, 1], w = clip w (linear view depth)
vec4 Project(vec3 world) {
    vec4 clip = uViewProj * vec4(world, 1.0);
    vec3 ndc = clip.xyz / clip.w;
    return vec4((ndc.xy * 0.5 + 0.5) * uViewport.zw + uViewport.xy, ndc.z * 0.5 + 0.5, clip.w);
}

float ViewDepth(vec3 world) {
    return (uViewProj * vec4(world, 1.0)).w;
}

// Matches the N64 fog the geometry was shaded with
float FogFactor(vec3 world) {
    vec4 clip = uViewProj * vec4(world, 1.0);
    return clamp((clip.z / clip.w * uFogMul + uFogOffset) / 255.0, 0.0, 1.0);
}

// Letterboxed or shrunk views leave the rest of the framebuffer untouched
bool OutsideViewport(vec2 fragCoord) {
    return any(lessThan(fragCoord, uViewport.xy)) || any(greaterThanEqual(fragCoord, uViewport.xy + uViewport.zw));
}

float IsSky(float depth) {
    return step(0.99999, depth);
}

float Hash12(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

float ValueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(Hash12(i), Hash12(i + vec2(1.0, 0.0)), f.x), mix(Hash12(i + vec2(0.0, 1.0)), Hash12(i + 1.0), f.x),
               f.y);
}

float InterleavedGradientNoise(vec2 fragCoord) {
    return fract(52.9829189 * fract(dot(fragCoord, vec2(0.06711056, 0.00583715))));
}

float Luma(vec3 c) {
    return dot(c, vec3(0.2126, 0.7152, 0.0722));
}

vec2 Rotate(vec2 v, float a) {
    float s = sin(a), c = cos(a);
    return vec2(c * v.x - s * v.y, s * v.x + c * v.y);
}

vec3 ShadowCoord(int cascade, vec3 world) {
    vec4 lp = uLightViewProj[cascade] * vec4(world, 1.0);
    return lp.xyz / lp.w * 0.5 + 0.5;
}

// Distance from a cascade's border in its own [0, 1] space; negative when outside
float CascadeEdge(vec3 uvz) {
    vec2 e = min(uvz.xy, 1.0 - uvz.xy);
    return uvz.z > 1.0 ? -1.0 : min(e.x, e.y);
}

// Single hardware-compared tap, clamped inside the cascade's half of the atlas
float ShadowTap(sampler2DShadow shadowMap, int cascade, vec2 uv, float z) {
    vec2 texel = vec2(1.0) / vec2(textureSize(shadowMap, 0));
    vec2 atlasUv = vec2((clamp(uv.x, 0.0, 1.0) + float(cascade)) * 0.5, clamp(uv.y, 0.0, 1.0));
    float lo = float(cascade) * 0.5 + texel.x;
    atlasUv.x = clamp(atlasUv.x, lo, lo + 0.5 - 2.0 * texel.x);
    return texture(shadowMap, vec3(atlasUv, z));
}

// Hardware-compared PCF over a rotated Poisson disk. Returns 1 when fully lit.
float SampleCascade(sampler2DShadow shadowMap, int cascade, vec3 world, vec3 normal, float nDotL, float noise) {
    vec3 offsetPos = world + normal * uShadowTexel[cascade] * (1.5 + 2.0 * (1.0 - abs(nDotL)));
    vec3 uvz = ShadowCoord(cascade, offsetPos);

    const vec2 disk[12] = vec2[](vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.696, 0.457),
                                 vec2(-0.203, 0.621), vec2(0.962, -0.195), vec2(0.473, -0.480),
                                 vec2(0.519, 0.767), vec2(0.185, -0.893), vec2(0.507, 0.064),
                                 vec2(0.896, 0.412), vec2(-0.322, -0.933), vec2(-0.792, -0.598));
    // In cascade space a texel is twice as wide as in the atlas
    vec2 texel = vec2(2.0, 1.0) / vec2(textureSize(shadowMap, 0));
    float bias = texel.y * 0.5;
    float angle = noise * 2.0 * PI;
    float lit = 0.0;
    for (int i = 0; i < 12; i++) {
        vec2 o = Rotate(disk[i], angle) * uShadowSoftness * texel;
        lit += ShadowTap(shadowMap, cascade, uvz.xy + o, uvz.z - bias);
    }
    return lit / 12.0;
}

// How open a point is toward one of the sky map's views: 1 when nothing above it blocks that view
float SkyVisibility(int view, vec3 world, float radiusTexels, float noise) {
    vec4 lp = uSkyViewProj[view] * vec4(world, 1.0);
    vec3 uvz = lp.xyz / lp.w * 0.5 + 0.5;
    if (CascadeEdge(uvz) <= 0.0) {
        return 1.0;
    }
    const vec2 disk[8] = vec2[](vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.203, 0.621), vec2(0.962, -0.195),
                                vec2(0.519, 0.767), vec2(0.185, -0.893), vec2(0.896, 0.412), vec2(-0.792, -0.598));
    vec2 texel = vec2(2.0, 1.0) / vec2(textureSize(uSkyMap, 0));
    float angle = noise * 2.0 * PI;
    float lit = 0.0;
    for (int i = 0; i < 8; i++) {
        lit += ShadowTap(uSkyMap, view, uvz.xy + Rotate(disk[i], angle) * radiusTexels * texel, uvz.z - 0.0004);
    }
    return lit / 8.0;
}

vec3 PosFromDepth(sampler2D depthTex, ivec2 p) {
    ivec2 q = clamp(p, ivec2(0), ivec2(uTexSize) - 1);
    return Unproject(vec2(q) + 0.5, texelFetch(depthTex, q, 0).r);
}

// Picks the flatter neighbor on each axis so silhouettes don't smear normals
vec3 ReconstructNormal(sampler2D depthTex, ivec2 p, vec3 center) {
    vec3 l = PosFromDepth(depthTex, p + ivec2(-1, 0));
    vec3 r = PosFromDepth(depthTex, p + ivec2(1, 0));
    vec3 d = PosFromDepth(depthTex, p + ivec2(0, -1));
    vec3 u = PosFromDepth(depthTex, p + ivec2(0, 1));
    float z = ViewDepth(center);
    vec3 dx = abs(ViewDepth(l) - z) < abs(ViewDepth(r) - z) ? center - l : r - center;
    vec3 dy = abs(ViewDepth(d) - z) < abs(ViewDepth(u) - z) ? center - d : u - center;
    vec3 n = normalize(cross(dx, dy));
    return dot(n, uEye - center) < 0.0 ? -n : n;
}

// Uses the near cascade where it covers the point, cross-fading into the far one near its border
float SampleShadow(sampler2DShadow shadowMap, vec3 world, vec3 normal, float noise) {
    float nDotL = dot(normal, uLightDir);
    float nearEdge = CascadeEdge(ShadowCoord(0, world));
    float nearLit = nearEdge > 0.0 ? SampleCascade(shadowMap, 0, world, normal, nDotL, noise) : 1.0;
    if (nearEdge > 0.1) {
        return nearLit;
    }

    float farEdge = CascadeEdge(ShadowCoord(1, world));
    if (farEdge <= 0.0) {
        return 1.0;
    }
    float farLit = SampleCascade(shadowMap, 1, world, normal, nDotL, noise);
    farLit = mix(1.0, farLit, smoothstep(0.0, 0.08, farEdge));
    return nearEdge > 0.0 ? mix(farLit, nearLit, nearEdge / 0.1) : farLit;
}

// Glow in the air around each local light: the light scattered along the view ray up to the first surface, with a
// soft core so it stays bright near the light and fades over its range. Integrated exactly, so it never flickers.
vec3 Halos(vec3 dir, float sceneDist) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uPointCount; i++) {
        float r = uPointRadius[i];
        vec3 toLight = uPointPos[i] - uEye;
        float along = dot(toLight, dir);
        float h2 = max(dot(toLight, toLight) - along * along, 0.0);
        if (h2 >= r * r) {
            continue;
        }
        float halfChord = sqrt(r * r - h2);
        float s0 = max(-along, -halfChord);
        float s1 = min(sceneDist - along, halfChord);
        if (s1 <= s0) {
            continue;
        }
        float core = clamp(r * 0.06, 8.0, 60.0);
        float k = sqrt(h2 + core * core);
        float glow = core * (atan(s1 / k) - atan(s0 / k)) / k;
        total += uPointColor[i] * glow * (1.0 - h2 / (r * r));
    }
    return total * 0.25;
}
)";

// Opaque stage, pass 1: shadow, ambient occlusion, bounce and point light at half resolution.
// Out0: rgb = bounce light, a = AO (1 = open). Out1: r = sun visibility (1 = lit), g = n.l, b = view depth,
// a = lightning. Out2: rgb = point light.
static const char* kLightingFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uSceneDepth;
uniform sampler2DShadow uShadowMap;
uniform float uShadowsOn;
uniform float uAoOn;
uniform float uBounceOn;
uniform float uAoRadius;

const int MAX_POINT_SHADOWS = 4;
uniform int uPointSlot[MAX_POINT_LIGHTS]; // Shadow atlas row, -1 without a shadow
uniform mat4 uPointFaceViewProj[MAX_POINT_SHADOWS * 6];
uniform sampler2DShadow uPointShadowMap;

layout(location = 0) out vec4 outAo;
layout(location = 1) out vec4 outShadow;
layout(location = 2) out vec4 outPoint;

float DepthAt(ivec2 p) {
    return texelFetch(uSceneDepth, clamp(p, ivec2(0), ivec2(uTexSize) - 1), 0).r;
}

vec3 PosAt(ivec2 p) {
    return Unproject(vec2(p) + 0.5, DepthAt(p));
}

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
float SamplePointShadow(int light, vec3 pos, vec3 n, float noise) {
    int slot = uPointSlot[light];
    vec3 lightPos = uPointPos[light];
    float faceTexels = float(textureSize(uPointShadowMap, 0).y) / float(MAX_POINT_SHADOWS);
    // A face texel covers about 2.2 * distance / faceTexels world units; offset along the normal by a couple of them
    float texelWorld = 2.2 * length(pos - lightPos) / faceTexels;
    vec3 p = pos + n * texelWorld * 2.0;
    int face = CubeFace(p - lightPos);
    vec4 clip = uPointFaceViewProj[slot * 6 + face] * vec4(p, 1.0);
    vec3 uvz = clip.xyz / clip.w * 0.5 + 0.5;

    const vec2 disk[8] = vec2[](vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.203, 0.621), vec2(0.962, -0.195),
                                vec2(0.519, 0.767), vec2(0.185, -0.893), vec2(0.896, 0.412), vec2(-0.792, -0.598));
    vec2 tile = vec2(1.0 / 6.0, 1.0 / float(MAX_POINT_SHADOWS));
    float faceTexel = 1.0 / faceTexels;
    float angle = noise * 2.0 * PI;
    float lit = 0.0;
    for (int i = 0; i < 8; i++) {
        vec2 uv = clamp(uvz.xy + Rotate(disk[i], angle) * 1.5 * faceTexel, faceTexel, 1.0 - faceTexel);
        vec2 atlasUv = (vec2(float(face), float(slot)) + uv) * tile;
        lit += texture(uPointShadowMap, vec3(atlasUv, uvz.z - 0.0002));
    }
    return lit / 8.0;
}

// Local lights with the game's falloff, color * (1 - (d / r)^2), lighting faces turned toward them
vec3 PointLight(vec3 pos, vec3 n, float noise) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uPointCount; i++) {
        vec3 toLight = uPointPos[i] - pos;
        float dist = length(toLight);
        float falloff = 1.0 - (dist * dist) / (uPointRadius[i] * uPointRadius[i]);
        if (falloff <= 0.0) {
            continue;
        }
        float nDotL = clamp(dot(n, toLight / max(dist, 1e-3)), 0.0, 1.0);
        if (nDotL <= 0.0) {
            continue;
        }
        float visibility = uPointSlot[i] >= 0 ? SamplePointShadow(i, pos, n, noise) : 1.0;
        total += uPointColor[i] * falloff * nDotL * visibility;
    }
    return total;
}

// A lightning strike lights everything turned toward it that it can see
float Lightning(vec3 pos, vec3 n, float noise) {
    float nDotL = dot(n, uLightningDir);
    if (uLightningFlash <= 0.0 || nDotL <= 0.0) {
        return 0.0;
    }
    return nDotL * SkyVisibility(1, pos + n * 8.0, 1.0, noise);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy) * 2;
    float depth = DepthAt(p);
    if (IsSky(depth) > 0.5 || OutsideViewport(vec2(p) + 0.5)) {
        outAo = vec4(0.0, 0.0, 0.0, 1.0);
        outShadow = vec4(1.0, 1.0, 60000.0, 0.0);
        outPoint = vec4(0.0);
        return;
    }

    vec3 pos = Unproject(vec2(p) + 0.5, depth);
    vec3 n = ReconstructNormal(uSceneDepth, p, pos);
    float noise = InterleavedGradientNoise(gl_FragCoord.xy);

    float visibility = 1.0;
    float nDotL = dot(n, uLightDir);
    if (uShadowsOn > 0.5 && uHasSun > 0.5) {
        visibility = SampleShadow(uShadowMap, pos, n, noise);
        // Faces turned from the light are in their own shadow
        visibility *= smoothstep(-0.02, 0.12, nDotL);
    }

    float ao = 1.0;
    vec3 bounce = vec3(0.0);
    if (uAoOn > 0.5 || uBounceOn > 0.5) {
        // Hemisphere samples around n, rotated per pixel and resolved by the composite blur
        vec3 t = normalize(abs(n.y) < 0.99 ? cross(n, vec3(0.0, 1.0, 0.0)) : cross(n, vec3(1.0, 0.0, 0.0)));
        vec3 b = cross(n, t);
        float viewZ = ViewDepth(pos);
        const int SAMPLES = 12;
        float occlusion = 0.0;
        float weightSum = 0.0;
        for (int i = 0; i < SAMPLES; i++) {
            float fi = float(i) + noise;
            float r = sqrt(fi / float(SAMPLES));
            float a = fi * 2.39996;
            float h = sqrt(1.0 - r * r);
            float scale = mix(0.15, 1.0, (fi / float(SAMPLES)) * (fi / float(SAMPLES)));
            vec3 dir = (t * cos(a) * r + b * sin(a) * r + n * h) * uAoRadius * scale;
            vec3 s = pos + dir;
            vec4 sp = Project(s);
            if (sp.x < 0.0 || sp.y < 0.0 || sp.x >= uTexSize.x || sp.y >= uTexSize.y) {
                continue;
            }
            ivec2 sPix = ivec2(sp.xy);
            vec3 hit = PosAt(sPix);
            float hitZ = ViewDepth(hit);
            float range = smoothstep(0.0, 1.0, uAoRadius / max(abs(viewZ - hitZ), 1e-3));
            float occluded = (hitZ < sp.w - 2.0) ? range : 0.0;
            occlusion += occluded;
            weightSum += 1.0;

            // Light bouncing off the occluder, weighted by how much it faces us
            vec3 toHit = hit - pos;
            float cosTheta = max(dot(normalize(toHit + 1e-4), n), 0.0);
            bounce += texelFetch(uSceneColor, sPix, 0).rgb * occluded * cosTheta;
        }
        if (weightSum > 0.0) {
            ao = 1.0 - occlusion / weightSum;
            bounce /= weightSum;
        }
    }

    outAo = vec4(bounce, ao);
    outShadow = vec4(visibility, nDotL * 0.5 + 0.5, min(ViewDepth(pos), 60000.0), Lightning(pos, n, noise));
    outPoint = vec4(PointLight(pos, n, noise), 1.0);
}
)";

// Opaque stage, pass 2: depth-aware blur of the lighting terms, then apply them to the scene
static const char* kOpaqueCompositeFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uSceneDepth;
uniform sampler2D uAoTex;
uniform sampler2D uShadowTex;
uniform sampler2D uPointTex;
uniform float uPointStrength;
uniform float uShadowStrength;
uniform float uAoStrength;
uniform float uBounceStrength;
uniform float uLightningStrength;

out vec4 fragColor;

// Light added to a surface eases into white past a knee instead of clipping, so bright surfaces keep their texture and
// overlapping lights don't stack into a flat white patch
vec3 SoftAdd(vec3 base, vec3 added) {
    vec3 start = max(base, vec3(0.7));
    vec3 room = max(1.0 - start, 1e-3);
    vec3 over = max(base + added - start, 0.0);
    return min(base + added, start) + room * (1.0 - exp(-over / room));
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 color = texelFetch(uSceneColor, p, 0).rgb;
    float depth = texelFetch(uSceneDepth, p, 0).r;
    if ((IsSky(depth) > 0.5 && uDebugView == 0) || OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(color, 1.0);
        return;
    }

    vec3 pos = Unproject(vec2(p) + 0.5, depth);
    float viewZ = ViewDepth(pos);

    // Depth-aware 4x4 upsample of the half resolution terms, which also smooths their per-pixel noise
    ivec2 halfSize = textureSize(uShadowTex, 0);
    ivec2 base = ivec2(floor((vec2(p) + 0.5) * 0.5 - 0.5));
    vec4 aoSum = vec4(0.0);
    vec3 pointSum = vec3(0.0);
    float shadowSum = 0.0;
    float lightningSum = 0.0;
    float wSum = 1e-4;
    for (int y = -1; y < 3; y++) {
        for (int x = -1; x < 3; x++) {
            ivec2 q = clamp(base + ivec2(x, y), ivec2(0), halfSize - 1);
            vec4 sh = texelFetch(uShadowTex, q, 0);
            float w = exp(-abs(sh.b - viewZ) / max(viewZ * 0.02, 1.0));
            aoSum += texelFetch(uAoTex, q, 0) * w;
            pointSum += texelFetch(uPointTex, q, 0).rgb * w;
            shadowSum += sh.r * w;
            lightningSum += sh.a * w;
            wSum += w;
        }
    }
    if (wSum < 0.01) {
        // No neighbor at this depth (thin silhouettes): fall back to the nearest texel
        ivec2 q = clamp(ivec2(vec2(p) * 0.5), ivec2(0), halfSize - 1);
        aoSum = texelFetch(uAoTex, q, 0);
        pointSum = texelFetch(uPointTex, q, 0).rgb;
        shadowSum = texelFetch(uShadowTex, q, 0).r;
        lightningSum = texelFetch(uShadowTex, q, 0).a;
        wSum = 1.0;
    }
    vec4 aoBounce = aoSum / wSum;
    float visibility = shadowSum / wSum;
    float ao = aoBounce.a;
    vec3 bounce = aoBounce.rgb;

    // Effects fade into the N64 fog the same way the geometry does
    float fogKeep = 1.0 - FogFactor(pos);

    // In shadow a surface keeps only its ambient share of the light
    vec3 total = uAmbientColor + uLightColor + vec3(1e-3);
    vec3 shadowTint = clamp(uAmbientColor / total, 0.0, 1.0);
    shadowTint = mix(vec3(1.0), shadowTint, uShadowStrength);
    vec3 lit = mix(shadowTint, vec3(1.0), visibility);
    lit = mix(vec3(1.0), lit, fogKeep);

    // Local lights add to the light a surface already has, so they stand out more in a dim scene: night, or indoors.
    // Gauged from the ambient light alone, which is the same on both sides of a shadow edge.
    float pointGain = clamp(0.5 / max(Luma(uAmbientColor), 1e-3), 1.0, 4.0);
    vec3 point = pointSum / wSum * uPointStrength * pointGain * fogKeep;
    // Cold white light from the strike, which casts its own hard shadows
    vec3 lightning = vec3(0.8, 0.87, 1.0) * 1.6 * uLightningFlash * uLightningStrength * (lightningSum / wSum) * fogKeep;
    point += lightning;

    float aoTerm = mix(1.0, ao, uAoStrength * fogKeep);
    vec3 result = SoftAdd(color * lit * aoTerm, color * point * aoTerm) + bounce * (color + 0.05) * uBounceStrength * fogKeep;

    if (uDebugView == 1) {
        result = vec3(visibility);
    } else if (uDebugView == 2) {
        result = vec3(ao);
    } else if (uDebugView == 3) {
        result = bounce;
    } else if (uDebugView == 4) {
        result = texelFetch(uShadowTex, ivec2(vec2(p) * 0.5), 0).ggg;
    } else if (uDebugView == 5) {
        result = fract(pos / 100.0);
    } else if (uDebugView == 8) {
        result = point;
    }
    fragColor = vec4(result, 1.0);
}
)";

// World stage, pass 0: ground mist and the glow of local lights in the air, at half resolution.
// rgb = light scattered toward the eye, a = transmittance (how much of the scene still shows through).
static const char* kFogFs = R"(
uniform sampler2D uSceneDepth;
uniform sampler2DShadow uShadowMap;
uniform float uShadowsValid;
uniform float uMist;        // Scene mist times the density setting
uniform float uMistGroundY; // Where the mist settles
uniform float uMistHeight;  // How quickly it thins above the ground
uniform float uHaze;        // Glow around local lights

out vec4 fragColor;

const float MIST_RANGE = 5000.0;            // Farther away the game's own fog takes over
const float MIST_EXTINCTION = 1.0 / 1800.0;  // At full density, at the ground

// A layer hugging the ground that drifts and thins in patches
float MistDensity(vec3 p) {
    float layer = exp(-max(p.y - uMistGroundY, 0.0) / uMistHeight);
    if (layer < 0.01) {
        return 0.0;
    }
    vec2 drift = uTime * vec2(9.0, 4.0);
    float n = ValueNoise((p.xz + drift) / 420.0) * 0.65 + ValueNoise((p.xz - drift * 1.7) / 130.0 + p.y / 200.0) * 0.35;
    // Flattening the layer packs the same mist closer to the ground; raising it spreads it out more gently
    float thickness = uMistHeight < 70.0 ? 70.0 / uMistHeight : sqrt(70.0 / uMistHeight);
    return uMist * MIST_EXTINCTION * thickness * layer * mix(0.15, 1.85, n);
}

// Henyey-Greenstein, relative to scattering evenly in every direction
float Phase(float g, float cosTheta) {
    return (1.0 - g * g) / pow(1.0 + g * g - 2.0 * g * cosTheta, 1.5);
}

// Mist lit like the surfaces around it: ambient light from all around, and the sun through its shadow map
vec4 MarchMist(vec3 dir, float sceneDist, float noise) {
    float dist = min(sceneDist, MIST_RANGE);
    const int STEPS = 12;
    float stepLen = dist / float(STEPS);
    vec3 ambient = mix(uAmbientColor, uFogColor, 0.5);
    bool sun = uHasSun > 0.5 && uLightDir.y > 0.0;
    vec3 sunLight = uLightColor * Phase(0.45, dot(dir, uLightDir));
    vec3 scatter = vec3(0.0);
    float trans = 1.0;
    for (int i = 0; i < STEPS; i++) {
        vec3 p = uEye + dir * (stepLen * (float(i) + noise));
        float density = MistDensity(p);
        if (density < 1e-7) {
            continue;
        }
        vec3 light = ambient;
        if (sun) {
            float visible = 1.0;
            if (uShadowsValid > 0.5) {
                vec3 uvz = ShadowCoord(1, p);
                visible = CascadeEdge(uvz) > 0.0 ? ShadowTap(uShadowMap, 1, uvz.xy, uvz.z - 0.001) : 1.0;
            }
            light += sunLight * visible * 0.5;
        }
        float absorbed = 1.0 - exp(-density * stepLen);
        scatter += trans * absorbed * light;
        trans *= 1.0 - absorbed;
    }
    return vec4(scatter, trans);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy) * 2;
    if (OutsideViewport(vec2(p) + 0.5)) {
        fragColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    float depth = texelFetch(uSceneDepth, clamp(p, ivec2(0), ivec2(uTexSize) - 1), 0).r;
    vec3 far = Unproject(vec2(p) + 0.5, min(depth, 0.9999));
    vec3 dir = normalize(far - uEye);
    float sceneDist = IsSky(depth) > 0.5 ? 1e9 : length(far - uEye);
    float noise = InterleavedGradientNoise(gl_FragCoord.xy + float(uFrame % 64) * 5.588238);

    vec4 mist = uMist > 0.0 ? MarchMist(dir, sceneDist, noise) : vec4(0.0, 0.0, 0.0, 1.0);
    vec3 halos = uHaze > 0.0 ? Halos(dir, sceneDist) * uHaze : vec3(0.0);
    fragColor = vec4(mist.rgb + halos, mist.a);
}
)";

// World stage, pass 1: wet surfaces, water reflections, mist and volumetric sun light
static const char* kWorldFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uSceneDepth;
uniform sampler2D uOpaqueDepth;
uniform sampler2DShadow uShadowMap;
uniform float uWaterOn;
uniform float uGodRaysOn;
uniform float uShadowsValid;
uniform float uWaterReflectivity;
uniform float uWaterWaves;
uniform float uGodRayStrength;
uniform float uShadowDistance;
uniform int uNumWater;
uniform vec4 uWaterRect[16];
uniform float uWaterY[16];
uniform sampler2D uFogTex;
uniform float uFogOn;
uniform float uInlineHaze; // Halos drawn here when there is no mist pass to carry them
uniform float uWetOn;
uniform float uWetness;
uniform float uRain;
uniform float uPuddleAmount;

out vec4 fragColor;

float OpaqueViewDepthAt(vec2 pix) {
    ivec2 q = clamp(ivec2(pix), ivec2(0), ivec2(uTexSize) - 1);
    float d = texelFetch(uOpaqueDepth, q, 0).r;
    return IsSky(d) > 0.5 ? 1e9 : ViewDepth(Unproject(vec2(q) + 0.5, d));
}

vec3 SkyColor(vec3 dir) {
    vec3 zenith = uFogColor * vec3(0.75, 0.85, 1.1) + vec3(0.02, 0.04, 0.08);
    return mix(uFogColor, zenith, clamp(dir.y * 1.5, 0.0, 1.0));
}

vec3 WaveNormal(vec2 xz) {
    float t = uTime;
    vec2 p = xz * 0.02;
    float dx = 0.0, dz = 0.0;
    dx += cos(p.x * 1.3 + p.y * 0.4 + t * 1.1) * 0.5;
    dz += cos(p.y * 1.1 - p.x * 0.5 + t * 0.9) * 0.5;
    dx += cos(p.x * 3.1 - p.y * 2.3 + t * 1.7) * 0.25;
    dz += cos(p.y * 2.9 + p.x * 1.9 + t * 1.5) * 0.25;
    dx += cos(p.x * 7.7 + p.y * 5.3 - t * 2.3) * 0.12;
    dz += cos(p.y * 8.3 - p.x * 4.1 - t * 2.1) * 0.12;
    return normalize(vec3(dx * uWaterWaves, 1.0, dz * uWaterWaves));
}

vec3 TraceReflection(vec3 origin, vec3 dir, int steps, out float hit) {
    hit = 0.0;
    float stepLen = 8.0;
    vec3 prev = origin;
    vec3 pos = origin;
    for (int i = 0; i < steps; i++) {
        pos += dir * stepLen;
        stepLen *= 1.12;
        vec4 sp = Project(pos);
        if (sp.w <= 0.0 || sp.x < 0.0 || sp.y < 0.0 || sp.x >= uTexSize.x || sp.y >= uTexSize.y) {
            break;
        }
        float sceneZ = OpaqueViewDepthAt(sp.xy);
        float diff = sp.w - sceneZ;
        if (diff > 0.0 && diff < stepLen * 2.0 + 20.0) {
            // Binary refine between the last miss and this hit
            vec3 a = prev, b = pos;
            for (int j = 0; j < 5; j++) {
                vec3 m = (a + b) * 0.5;
                vec4 mp = Project(m);
                if (mp.w > OpaqueViewDepthAt(mp.xy)) {
                    b = m;
                } else {
                    a = m;
                }
            }
            vec4 hp = Project(b);
            vec2 uv = hp.xy / uTexSize;
            vec2 edge = smoothstep(vec2(0.0), vec2(0.1), uv) * smoothstep(vec2(0.0), vec2(0.1), 1.0 - uv);
            hit = edge.x * edge.y;
            return texelFetch(uSceneColor, ivec2(hp.xy), 0).rgb;
        }
        prev = pos;
    }
    return vec3(0.0);
}

vec3 ApplyWater(vec3 color, vec3 dir, float sceneDist, float noise) {
    float best = sceneDist + 4.0;
    int found = -1;
    for (int i = 0; i < 16; i++) {
        if (i >= uNumWater) {
            break;
        }
        float y = uWaterY[i];
        if (uEye.y <= y || dir.y > -1e-4) {
            continue;
        }
        float t = (y - uEye.y) / dir.y;
        vec3 h = uEye + dir * t;
        vec4 r = uWaterRect[i];
        if (t > 0.0 && t < best && h.x >= r.x && h.x <= r.z && h.z >= r.y && h.z <= r.w) {
            best = t;
            found = i;
        }
    }
    if (found < 0) {
        return uDebugView == 6 ? vec3(0.0) : color;
    }

    vec3 hitPos = uEye + dir * best;
    vec3 n = WaveNormal(hitPos.xz);
    vec3 r = reflect(dir, n);
    r.y = abs(r.y);

    float hit;
    vec3 refl = TraceReflection(hitPos + r * 2.0, r, 40, hit);
    refl = mix(SkyColor(r), refl, hit);

    float cosTheta = clamp(dot(-dir, n), 0.0, 1.0);
    float fresnel = 0.02 + 0.98 * pow(1.0 - cosTheta, 5.0);
    float amount = clamp(uWaterReflectivity * mix(0.2, 1.0, fresnel), 0.0, 1.0);

    vec3 result = mix(color, refl, amount);

    if (uHasSun > 0.5 && uShadowsValid > 0.5) {
        vec3 h = normalize(uLightDir - dir);
        float spec = pow(max(dot(n, h), 0.0), 1500.0) * 3.0 * fresnel + pow(max(dot(n, h), 0.0), 80.0) * 0.08;
        float vis = SampleShadow(uShadowMap, hitPos, vec3(0.0, 1.0, 0.0), noise);
        result += uLightColor * spec * vis * step(0.0, uLightDir.y);
    }

    float fogKeep = 1.0 - FogFactor(hitPos);
    result = mix(color, result, fogKeep);
    return uDebugView == 6 ? vec3(amount, hit, 0.0) : result;
}

// How much water stands on the ground here, fixed in the world: broad pools with finer patches through them
float StandingWater(vec2 xz) {
    vec2 p = xz / 320.0;
    float broad = ValueNoise(p) * 0.6 + ValueNoise(p * 2.3 + 17.0) * 0.3 + ValueNoise(p * 5.1 + 3.0) * 0.1;
    return broad * 0.8 + ValueNoise(xz / 45.0 + 9.0) * 0.2;
}

// Uneven ground under a thin film of water, so its reflection breaks up instead of mirroring
vec2 FilmSlope(vec2 xz) {
    vec2 p = xz / 14.0;
    float h = ValueNoise(p);
    return vec2(ValueNoise(p + vec2(0.1, 0.0)) - h, ValueNoise(p + vec2(0.0, 0.1)) - h) * 10.0;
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

// Rain soaks surfaces open to the sky and darkens them. Where water stands on the ground it reflects: a thin, uneven film
// around the edges and rippling puddles in the deepest spots. Fewer puddles shrink both into scattered patches.
vec3 ApplyWet(vec3 color, ivec2 p, vec3 dir, float noise) {
    float depth = texelFetch(uOpaqueDepth, p, 0).r;
    if (IsSky(depth) > 0.5) {
        return uDebugView == 9 ? vec3(0.0) : color;
    }
    vec3 pos = Unproject(vec2(p) + 0.5, depth);
    // Leave translucent surfaces drawn in front alone
    float frontDepth = texelFetch(uSceneDepth, p, 0).r;
    if (ViewDepth(Unproject(vec2(p) + 0.5, frontDepth)) < ViewDepth(pos) - 2.0) {
        return uDebugView == 9 ? vec3(0.0) : color;
    }

    vec3 n = ReconstructNormal(uOpaqueDepth, p, pos);
    // Rain is tested from well above the surface, so people and other low things don't leave dry spots under them;
    // roofs and awnings are higher. Covered ground still stays half damp from splashes.
    float exposure =
        uRainMapValid > 0.5 ? SkyVisibility(0, pos + n * 6.0 + vec3(0.0, 150.0, 0.0), 2.5, noise) : 1.0;
    float wet = uWetness * mix(0.5, 1.0, exposure) * mix(0.25, 1.0, smoothstep(-0.2, 0.9, n.y));
    float water = StandingWater(pos.xz);
    float puddleStart = mix(0.85, 0.45, uPuddleAmount);
    float filmStart = puddleStart - mix(0.06, 0.22, uPuddleAmount);
    float soak = exposure * smoothstep(0.4, 1.0, uWetness);
    float puddle = smoothstep(puddleStart, puddleStart + 0.04, water) * smoothstep(0.96, 0.995, n.y) * soak;
    float film = smoothstep(filmStart, puddleStart, water) * smoothstep(0.6, 0.95, n.y) * soak;
    if (uDebugView == 9) {
        return vec3(wet, puddle, film);
    }
    if (wet <= 0.002) {
        return color;
    }

    // Soaked surfaces are darker and a little richer, standing water darker still
    vec3 result = color * mix(1.0, 0.6, wet) * mix(1.0, 0.85, film) * mix(1.0, 0.75, puddle);
    result = max(mix(vec3(Luma(result)), result, 1.0 + 0.2 * wet), 0.0);

    // Puddles lie level and ripple; the film follows the bumps of the ground beneath it
    vec2 slope = puddle > 0.0 ? RippleSlope(pos.xz) * 0.35 * puddle : vec2(0.0);
    slope += FilmSlope(pos.xz) * 0.12 * (1.0 - puddle);
    vec3 rn = normalize(mix(n, vec3(0.0, 1.0, 0.0), puddle) + vec3(-slope.x, 0.0, -slope.y));
    float cosTheta = clamp(dot(-dir, rn), 0.0, 1.0);
    float fresnel = 0.02 + 0.98 * pow(1.0 - cosTheta, 5.0);
    // Merely damp surfaces keep only a faint glancing sheen
    float amount = max(fresnel * 0.08 * wet, max(mix(0.05, 0.55, fresnel) * film, mix(0.4, 1.0, fresnel) * 0.9 * puddle));

    // Faint sheens only show the sky; tracing the scene is kept for reflections strong enough to see
    vec3 r = reflect(dir, rn);
    r.y = abs(r.y);
    vec3 refl = SkyColor(r);
    if (amount > 0.08) {
        float hit;
        vec3 traced = TraceReflection(pos + rn * 2.0, r, 28, hit);
        refl = mix(refl, traced, hit);
    }
    result = mix(result, refl, amount);

    float fogKeep = 1.0 - FogFactor(pos);
    return mix(color, result, fogKeep);
}

// Depth-aware upsample of the half resolution mist, so it doesn't bleed across silhouettes
vec4 FogAt(ivec2 p) {
    float z = ViewDepth(PosFromDepth(uSceneDepth, p));
    ivec2 halfSize = textureSize(uFogTex, 0);
    vec2 f = (vec2(p) + 0.5) * 0.5 - 0.5;
    ivec2 base = ivec2(floor(f));
    vec2 t = fract(f);
    vec4 sum = vec4(0.0);
    float wSum = 0.0;
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 2; x++) {
            ivec2 q = clamp(base + ivec2(x, y), ivec2(0), halfSize - 1);
            float zq = ViewDepth(PosFromDepth(uSceneDepth, q * 2));
            float bilinear = (x == 0 ? 1.0 - t.x : t.x) * (y == 0 ? 1.0 - t.y : t.y);
            float w = bilinear * exp(-abs(zq - z) / max(z * 0.03, 1.0)) + 1e-5;
            sum += texelFetch(uFogTex, q, 0) * w;
            wSum += w;
        }
    }
    return sum / wSum;
}

vec3 ApplyGodRays(vec3 color, vec3 dir, float sceneDist, float noise) {
    const int STEPS = 20;
    float maxDist = min(sceneDist, uShadowDistance);
    float stepLen = maxDist / float(STEPS);
    float lit = 0.0;
    for (int i = 0; i < STEPS; i++) {
        vec3 p = uEye + dir * (stepLen * (float(i) + noise));
        vec3 uvz = ShadowCoord(1, p);
        lit += CascadeEdge(uvz) > 0.0 ? ShadowTap(uShadowMap, 1, uvz.xy, uvz.z - 0.001) : 1.0;
    }
    lit /= float(STEPS);

    // Henyey-Greenstein forward scattering toward the sun
    float g = 0.55;
    float cosTheta = dot(dir, uLightDir);
    float phase = (1.0 - g * g) / (4.0 * PI * pow(1.0 + g * g - 2.0 * g * cosTheta, 1.5));
    float density = 1.0 - exp(-maxDist / (uShadowDistance * 1.5));
    return color + uLightColor * lit * phase * density * uGodRayStrength * 0.5;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 color = texelFetch(uSceneColor, p, 0).rgb;
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(color, 1.0);
        return;
    }
    float opaqueDepth = texelFetch(uOpaqueDepth, p, 0).r;
    vec3 farPos = Unproject(vec2(p) + 0.5, min(opaqueDepth, 0.9999));
    vec3 dir = normalize(farPos - uEye);
    float sceneDist = IsSky(opaqueDepth) > 0.5 ? 1e9 : length(farPos - uEye);
    float noise = InterleavedGradientNoise(gl_FragCoord.xy + float(uFrame % 64) * 5.588238);

    if (uWetOn > 0.5) {
        color = ApplyWet(color, p, dir, noise);
    }
    if (uWaterOn > 0.5) {
        color = ApplyWater(color, dir, sceneDist, noise);
    }
    if (uFogOn > 0.5) {
        vec4 fog = FogAt(p);
        color = uDebugView == 10 ? fog.rgb + vec3(0.0, 0.0, 1.0 - fog.a) : color * fog.a + fog.rgb;
    }
    if (uInlineHaze > 0.0) {
        float frontDepth = texelFetch(uSceneDepth, p, 0).r;
        vec3 front = Unproject(vec2(p) + 0.5, min(frontDepth, 0.9999));
        float frontDist = IsSky(frontDepth) > 0.5 ? 1e9 : length(front - uEye);
        color += Halos(normalize(front - uEye), frontDist) * uInlineHaze;
    }
    if (uGodRaysOn > 0.5 && uHasSun > 0.5 && uShadowsValid > 0.5) {
        color = ApplyGodRays(color, dir, sceneDist, noise);
    }
    fragColor = vec4(color, 1.0);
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
    float z = IsSky(d) > 0.5 ? 1e6 : ViewDepth(Unproject(vec2(q) + 0.5, d));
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

    const int TAPS = 32;
    vec3 sum = center;
    float wSum = 1.0;
    float rot = InterleavedGradientNoise(gl_FragCoord.xy) * 2.0 * PI;
    for (int i = 1; i < TAPS; i++) {
        float r = sqrt(float(i) / float(TAPS)) * coc;
        float a = float(i) * 2.39996 + rot;
        ivec2 q = clamp(p + ivec2(vec2(cos(a), sin(a)) * r), ivec2(uViewport.xy), ivec2(uViewport.xy + uViewport.zw) - 1);
        // Only taps that are themselves blurred this much may spread, so sharp subjects don't bleed
        float w = smoothstep(r * 0.6, r, CocAt(q));
        sum += texelFetch(uSceneColor, q, 0).rgb * w;
        wSum += w;
    }
    fragColor = vec4(sum / wSum, 1.0);
}
)";

static const char* kBloomPrefilterFs = R"(
uniform sampler2D uSource;
uniform float uThreshold;
out vec4 fragColor;
void main() {
    vec3 c = texture(uSource, vUv).rgb;
    float l = Luma(c);
    float knee = 0.15;
    float soft = clamp(l - uThreshold + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 1e-4);
    float contrib = max(soft, l - uThreshold) / max(l, 1e-4);
    fragColor = vec4(c * contrib, 1.0);
}
)";

static const char* kBloomDownFs = R"(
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
uniform sampler2D uShadowRaw;

out vec4 fragColor;

vec3 SoftClip(vec3 c) {
    vec3 over = max(c - 0.8, 0.0);
    return min(c, 0.8) + 0.2 * (1.0 - exp(-over / 0.2));
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 c = texelFetch(uSceneColor, p, 0).rgb;
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(c, 1.0);
        return;
    }
    vec2 uv = (gl_FragCoord.xy - uViewport.xy) / uViewport.zw;

    if (uBloomOn > 0.5) {
        c += texture(uBloom, gl_FragCoord.xy / uTexSize).rgb * uBloomStrength;
    }

    if (uGradingOn > 0.5) {
        c *= uExposure;
        c *= vec3(1.0 + uWarmth * 0.08, 1.0, 1.0 - uWarmth * 0.08);
        float l = Luma(c);
        c = mix(vec3(l), c, uSaturation);
        // Contrast around mid grey in a perceptual space
        vec3 g = pow(max(c, 0.0), vec3(1.0 / 2.2));
        g = (g - 0.5) * uContrast + 0.5;
        c = pow(max(g, 0.0), vec3(2.2));
    }

    c = SoftClip(c);

    if (uVignetteOn > 0.5) {
        vec2 d = (uv - 0.5) * vec2(uViewport.z / uViewport.w, 1.0);
        c *= 1.0 - uVignetteStrength * smoothstep(0.35, 1.1, length(d) * 1.2);
    }

    if (uDebugView == 7) {
        vec2 inset = (gl_FragCoord.xy - uViewport.xy) / (uViewport.w * 0.45) * vec2(0.5, 1.0);
        if (inset.x < 1.0 && inset.y < 1.0) {
            c = vec3(pow(texture(uShadowRaw, inset).r, 8.0));
        }
    }

    // Break up 8-bit banding from the grading
    c += (Hash12(gl_FragCoord.xy + float(uFrame % 64)) - 0.5) / 255.0;
    fragColor = vec4(c, 1.0);
}
)";

} // namespace Fast::PostFxShaders
