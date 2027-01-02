#pragma once

// Built-in GLSL for explosions. See gfx_opengl_postfx_shaders.h for how programs are put together.

namespace Fast::PostFxShaders {

// What both of its shaders know of the blast. Needs kPreludeCore.
static const char* kBlastCommon = R"(
uniform vec4 uBlast;      // Its middle, w = how far its fire reaches
uniform vec4 uBlastTime;  // Seconds since it went off, seconds it lasts, its seed, how fast it rises
uniform vec3 uBlastCore;
uniform vec3 uBlastEdge;
uniform float uBlastSmoke; // How much of it turns to smoke
uniform float uBlastTall;  // Its height as a share of its width, 1 or more
uniform float uBlastGlow;

const float RAGGED = 1.45;      // How far its billows stray from round
const float NOISE_REACH = 0.36; // How far from its middle the noise strays, but for specks too faint to see
const float BLAST_REACH = 1.0 + NOISE_REACH * RAGGED; // How many times its radius any of it lies within

// It bursts out at once and then barely grows
float Grown() {
    return 1.0 - exp(-uBlastTime.x * 9.0);
}

float FireRadius() {
    return uBlast.w * (0.3 + 0.62 * Grown() + 0.16 * uBlastTime.x);
}

vec3 FireMiddle() {
    float t = uBlastTime.x;
    return uBlast.xyz + vec3(0.0, uBlast.w * uBlastTime.w * (0.25 * Grown() + 0.5 * t), 0.0);
}
)";

// The fire, on a card that covers it or the whole view from inside it, then BLAST_SPARKS sparks. Needs kNoise,
// kPreludeCore and kBlastCommon.
static const char* kBlastVs = R"(
out vec2 vAt;
flat out vec3 vSpark; // A spark's light, negative for the fire itself
flat out float vSparkDepth;

const float SPARK_WIDTH = 0.011; // Of the blast's radius
const float SPARK_MIN_PIXELS = 0.7;

vec4 FireCorner(vec2 corner) {
    vec3 middle = FireMiddle();
    float reach = FireRadius() * BLAST_REACH * uBlastTall;
    // The flash shines further out than the fire, but is gone by the time that has risen
    reach = uBlastTime.x < 0.4 ? max(reach, uBlast.w * 2.1) : reach;
    vec3 off = middle - uEye;
    float away = length(off);
    if (away < reach * 1.15) {
        return vec4(corner, -1.0, 1.0);
    }
    vec3 dir = off / away;
    vec3 right = normalize(cross(dir, abs(dir.y) > 0.95 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    vec3 up = cross(right, dir);
    float wide = reach * away / sqrt(away * away - reach * reach); // As the eye sees the sphere's edge
    vec4 clip = uViewProj * vec4(middle + (right * corner.x + up * corner.y) * wide, 1.0);
    // As far off as its middle, for when it is depth tested
    return clip.w > 1.0 ? vec4(clip.xy, clamp(clip.z, -clip.w, clip.w), clip.w) : vec4(corner, -1.0, 1.0);
}

// Flung out, slowed by the air and pulled down
vec3 SparkAt(vec3 dir, float speed, float t) {
    return uBlast.xyz + dir * speed * (1.0 - exp(-3.2 * t)) / 3.2 - vec3(0.0, 150.0 * t * t, 0.0);
}

vec4 SparkCorner(float id, vec2 corner) {
    vec4 h = Hash4(vec2(id, uBlastTime.z * 3.1)), k = Hash4(vec2(id + 0.5, uBlastTime.z * 5.7));
    float t = uBlastTime.x, life = mix(0.3, 1.1, h.w * h.w);
    vSpark = vec3(0.0);
    if (t >= life) {
        return vec4(2.0, 2.0, 2.0, 1.0);
    }
    float turn = h.x * 6.28318, rise = mix(-0.25, 1.0, h.y);
    vec3 dir = vec3(cos(turn) * sqrt(1.0 - rise * rise), rise, sin(turn) * sqrt(1.0 - rise * rise));
    float speed = uBlast.w * mix(2.2, 7.5, h.z);
    vec4 head = uViewProj * vec4(SparkAt(dir, speed, t), 1.0);
    vec4 tail = uViewProj * vec4(SparkAt(dir, speed, max(t - 0.035, 0.0)), 1.0);
    if (min(head.w, tail.w) < 5.0) {
        return vec4(2.0, 2.0, 2.0, 1.0);
    }
    vec2 halfView = uViewport.zw * 0.5;
    vec2 a = head.xy / head.w * halfView, b = tail.xy / tail.w * halfView;
    float pixels = uBlast.w * SPARK_WIDTH * mix(0.6, 1.3, k.x) * length(vec3(uViewProj[0].y, uViewProj[1].y, uViewProj[2].y)) *
                   halfView.y / head.w;
    float width = max(pixels, SPARK_MIN_PIXELS) * 2.0;
    vec2 along = a - b;
    along = length(along) > 0.01 ? normalize(along) : vec2(0.0, 1.0);
    vec2 middle = (a + b) * 0.5;
    vec2 at = middle + along * corner.y * (length(a - b) * 0.5 + width) + vec2(along.y, -along.x) * corner.x * width;
    float cool = t / life;
    vSpark = mix(mix(uBlastCore, vec3(1.0), 0.4), uBlastEdge, cool) * (3.2 * (1.0 - cool) * min(pixels / SPARK_MIN_PIXELS, 1.0));
    vSparkDepth = head.w;
    return vec4(at / halfView * head.w, clamp(head.z, -head.w, head.w), head.w);
}

void main() {
    int quad = gl_VertexID / 6, v = gl_VertexID % 6;
    vec2 corner = vec2(v == 1 || v == 2 || v == 4 ? 1.0 : -1.0, v == 2 || v == 4 || v == 5 ? 1.0 : -1.0);
    vAt = corner;
    vSpark = vec3(-1.0);
    vSparkDepth = 0.0;
    gl_Position = quad == 0 ? FireCorner(corner) : SparkCorner(float(quad), corner);
}
)";

// Marched through, so it is round, lies behind and before things and lights its own smoke. Blended with GL_ONE,
// GL_ONE_MINUS_SRC_ALPHA. Needs kLatticeNoise and kBlastCommon.
static const char* kBlastFs = R"(
in vec2 vAt;
flat in vec3 vSpark;
flat in float vSparkDepth;

uniform sampler2D uOpaqueDepth;
uniform float uSoftOn; // uOpaqueDepth holds the opaque world
uniform float uFogOn;
uniform float uFireHalfOn; // The fire is in these two, drawn with HALF_FIRE
uniform sampler2D uFireHalf;
uniform sampler2D uFireHalfDepth;

layout(location = 0) out vec4 fragColor;
#ifdef FRONT_DEPTH_OUT
layout(location = FRONT_DEPTH_OUT) out vec4 outFrontDepth;
#endif

const int STEPS = 24;
const float THICK = 7.0;         // How soon a radius of its fire hides what is behind
const float SMOKE_THICK = 4.5;   // ...and of its smoke

// Each finer layer of billows lies turned from the last, which hides the grid they are made on
const mat3 TURN = mat3(0.00, 0.80, 0.60, -0.80, 0.36, -0.48, -0.60, -0.48, 0.64);

float Billows(vec3 p) {
    p = TURN * p;
    float n = LatticeNoise3(p) * 0.5;
    p = TURN * p * 2.03 + 5.7;
    n += LatticeNoise3(p) * 0.3;
    p = TURN * p * 2.11 + 11.3;
    return n + LatticeNoise3(p) * 0.2 - 0.5;
}

// Where in the billows a point lies. They roll outward as it bursts, and up through it after.
vec3 BillowsAt(vec3 q) {
    return q * (3.2 - 1.1 * Grown()) - vec3(0.0, uBlastTime.x * 1.1, 0.0) + uBlastTime.z * vec3(3.1, 7.3, 5.9);
}

// How thick it is at a point and how hot, from its middle in radii
vec2 FireAt(vec3 q) {
    float t = uBlastTime.x, far = length(q);
    if (far >= BLAST_REACH) {
        return vec2(0.0);
    }
    float n = Billows(BillowsAt(q));
    float within = 1.0 - far + n * RAGGED;
    // As it dies it comes apart from the outside in
    float age = t / uBlastTime.y;
    within -= 0.9 * smoothstep(0.25, 1.0, age);
    float thick = smoothstep(0.0, 0.4, within) * (1.0 - smoothstep(0.6, 1.0, age));
    // It cools into smoke in patches, which leaves the fire in the folds between them
    float heat = (within * 1.15 + n * 1.5 + 0.35) * 1.5 * exp(-1.4 * t) - t * mix(0.5, 1.25, uBlastSmoke) + n * min(t * 5.0, 2.2);
    return vec2(thick, heat);
}

// From nothing through its edge's color to a nearly white heart
vec3 FireColor(float heat) {
    vec3 color = uBlastEdge * 0.45 * smoothstep(0.0, 0.35, heat);
    color = mix(color, mix(uBlastEdge, uBlastCore, 0.5) * 1.1, smoothstep(0.2, 0.6, heat));
    color = mix(color, uBlastCore * 1.25, smoothstep(0.55, 1.2, heat));
    return mix(color, mix(uBlastCore, vec3(1.0), 0.4) * 2.2, smoothstep(1.25, 2.2, heat));
}

// How much light gets to a point of the smoke through the billows between, from the sun or else from above
float SmokeLit(vec3 q) {
    vec3 to = uHasSun > 0.5 && uLightDir.y > 0.0 ? normalize(uLightDir + vec3(0.0, 0.5, 0.0)) : vec3(0.0, 1.0, 0.0);
    vec3 nearer = q + to * 0.28;
    return exp(-2.6 * max(1.0 - length(nearer) + Billows(BillowsAt(nearer)) * RAGGED, 0.0));
}

vec3 SmokeColor(vec3 q) {
    vec3 sky = min(uAmbientColor * 0.6 + uLightColor * 0.75 * SmokeLit(q), vec3(1.2));
    vec3 glow = uBlastEdge * 0.35 * exp(-2.6 * uBlastTime.x) * (1.0 - min(length(q), 1.0));
    return vec3(0.46, 0.43, 0.4) * (sky + 0.06) + glow;
}

void Write(vec3 light, float hides, float depth, vec3 at) {
    light = uFogOn > 0.5 ? mix(light, uFogColor * hides, FogFactor(at)) : light;
    fragColor = vec4(light, hides);
#ifdef FRONT_DEPTH_OUT
    outFrontDepth = vec4(hides > 0.3 ? depth : 65504.0, 1.0, 0.0, 1.0);
#endif
}

// How far off what hides the fire lies. Past all of the fire it doesn't matter.
float SolidDepth(vec2 fragCoord, float behind) {
    float past = length(FireMiddle() - uEye) + FireRadius() * BLAST_REACH * uBlastTall;
    return behind < 1.0 ? min(LinearDepth(fragCoord, behind), past) : past;
}

// The fire from half resolution, cut off sharply by what lies before it. Averages 2 by 2 texels wherever it reads, in
// which every grain HALF_FIRE starts its steps with lies once.
void WriteFireHalf(ivec2 pixel, float behind) {
    float z = SolidDepth(gl_FragCoord.xy, behind);
    vec2 at = vec2(pixel) * 0.5 - 0.5, t = fract(at);
    ivec2 base = ivec2(floor(at)), last = textureSize(uFireHalf, 0) - 1;
    vec3 across = vec3(1.0 - t.x, 1.0, t.x) * 0.5, up = vec3(1.0 - t.y, 1.0, t.y) * 0.5;
    vec4 fire = vec4(0.0);
    float total = 0.0, front = 65504.0;
    for (int y = 0; y < 3; y++) {
        for (int x = 0; x < 3; x++) {
            ivec2 q = clamp(base + ivec2(x, y), ivec2(0), last);
            vec2 depths = texelFetch(uFireHalfDepth, q, 0).rg; // Its front, and what hides it
            float weight = across[x] * up[y] * exp(-abs(depths.y - z) / max(z * 0.03, 1.0)) + 1e-5;
            fire += texelFetch(uFireHalf, q, 0) * weight;
            total += weight;
            front = min(front, depths.x);
        }
    }
    fire /= total;
    if (max(fire.a, max(fire.r, fire.g)) < 0.004) {
        discard;
    }
    fragColor = fire;
#ifdef FRONT_DEPTH_OUT
    outFrontDepth = vec4(fire.a > 0.3 ? front : 65504.0, 1.0, 0.0, 1.0);
#endif
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
#ifdef HALF_FIRE
    pixel = min(pixel * 2, ivec2(uTexSize) - 1);
#endif
    vec2 fragCoord = vec2(pixel) + 0.5;
    float behind = uSoftOn > 0.5 ? texelFetch(uOpaqueDepth, pixel, 0).r : 1.0;
    if (vSpark.r >= 0.0) {
        if (behind < 1.0 && LinearDepth(gl_FragCoord.xy, behind) < vSparkDepth) {
            discard;
        }
        float across = exp(-3.5 * vAt.x * vAt.x) * (1.0 - vAt.y * vAt.y);
        Write(vSpark * across * uBlastGlow, 0.0, 0.0, uBlast.xyz);
        return;
    }

    if (uFireHalfOn > 0.5) {
        WriteFireHalf(pixel, behind);
        return;
    }

    vec3 middle = FireMiddle();
    float radius = FireRadius();
    vec3 dir = normalize(Unproject(fragCoord, 0.5) - uEye);
    float solid = behind < 1.0 ? length(Unproject(fragCoord, behind) - uEye) : 1e9;
    // The ray in radii from its middle, where a tall one is round too
    vec3 squash = vec3(1.0, 1.0 / uBlastTall, 1.0) / radius;
    vec3 eye = (uEye - middle) * squash, along = dir * squash;
    float along2 = dot(along, along);
    float nearest = -dot(eye, along) / along2;
    float half2 = nearest * nearest - (dot(eye, eye) - BLAST_REACH * BLAST_REACH) / along2;

    // The flash, gone in an instant
    float flashAt = dot(uBlast.xyz - uEye, dir);
    vec3 flashOff = uEye + dir * flashAt - uBlast.xyz;
    float flash = 4.0 * smoothstep(25.0, 75.0, uBlast.w) * exp(-uBlastTime.x * 20.0) * exp(-2.5 * dot(flashOff, flashOff) / (uBlast.w * uBlast.w)) *
                  smoothstep(-0.4, 0.2, (solid - flashAt) / uBlast.w) * step(0.0, flashAt);
    vec3 light = mix(uBlastCore, vec3(1.0), 0.6) * flash * uBlastGlow;

    float left = 1.0, front = 0.0;
    if (half2 > 0.0) {
        float from = max(nearest - sqrt(half2), 1.0), to = min(nearest + sqrt(half2), solid);
        float stride = (to - from) / float(STEPS);
#ifdef HALF_FIRE
        ivec2 odd = ivec2(gl_FragCoord.xy) & 1;
        float grain = (float((odd.x ^ odd.y) * 2 + odd.y) + 0.5) * 0.25;
#else
        float grain = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
#endif
        for (int i = 0; i < STEPS && stride > 0.0 && left > 0.03; i++) {
            float at = from + (float(i) + grain) * stride;
            vec3 q = eye + along * at;
            vec2 fire = FireAt(q);
            if (fire.x <= 0.001) {
                continue;
            }
            float burning = clamp(fire.y * 1.6, 0.0, 1.0);
            float share = 1.0 - exp(-fire.x * mix(SMOKE_THICK * uBlastSmoke, THICK, burning) * stride / radius);
            vec3 shade = FireColor(fire.y) * uBlastGlow;
            if (burning < 1.0 && uBlastSmoke > 0.0) {
                shade += SmokeColor(q) * uBlastSmoke * (1.0 - burning);
            }
            light += shade * share * left;
            left *= 1.0 - share;
            front = front == 0.0 && left < 0.7 ? at : front;
        }
    }
    float hides = 1.0 - left;
#ifndef HALF_FIRE
    if (hides < 0.004 && flash < 0.004) {
        discard;
    }
#endif
    vec3 seen = uEye + dir * (front > 0.0 ? front : max(nearest, 1.0));
    Write(light, hides, (uViewProj * vec4(seen, 1.0)).w, seen);
#ifdef HALF_FIRE
    outFrontDepth.g = SolidDepth(fragCoord, behind);
#endif
}
)";

} // namespace Fast::PostFxShaders
