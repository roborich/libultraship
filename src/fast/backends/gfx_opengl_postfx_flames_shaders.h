#pragma once

// Built-in GLSL for flames. See gfx_opengl_postfx_shaders.h for how programs are put together.

namespace Fast::PostFxShaders {

// Each instance is a flame: its card, grown to leave room for its tongues and sway, then FLAME_EMBERS embers that rise
// from it. Needs kNoise and kPreludeCore.
static const char* kFlameVs = R"(
layout(location = 0) in vec4 aBase;  // The middle of the card's foot, w = seed
layout(location = 1) in vec4 aUp;    // The card's whole height, w = alpha
layout(location = 2) in vec4 aRight; // Half its width, w = how much of its second sheet shows
layout(location = 3) in vec4 aCore;
layout(location = 4) in vec4 aEdge;
layout(location = 5) in vec4 aLean; // How far its tip trails

uniform float uFlameTime;
uniform float uFlameEmbers; // Share of them that show

out vec2 vAt; // Half widths from the flame's middle and heights up it, or an ember's corner
out vec3 vWorld;
flat out vec4 vSeedAlpha; // y = alpha, z = its half width as a share of its height, w = its pace
flat out vec3 vCore;
flat out vec3 vEdge;
flat out vec3 vEmber; // An ember's light, negative for the flame itself
flat out float vDepth; // How much of its second sheet shows

const vec2 CARD_SIDE = vec2(-1.62, 1.62);
const vec2 CARD_ENDS = vec2(-0.01, 1.32);
const float TORCH_HEIGHT = 43.0;      // World units. Larger flames flicker slower and smaller ones faster.
const float EMBERS_FROM = 24.0;       // ...below which a flame throws no embers
const float EMBER_MIN_PIXELS = 0.8;   // Smaller ones grow to this radius and dim to match

// How far the flame's middle has strayed from its card at a height
vec3 LeanAt(float y) {
    return aLean.xyz * y * y / (0.6 + 0.4 * max(y, 1.0));
}

// Always turned to the eye around the flame's own axis
vec3 SideOf(vec3 toEye) {
    vec3 side = cross(aUp.xyz, toEye);
    return dot(side, side) > 1e-4 ? normalize(side) * length(aRight.xyz) : aRight.xyz;
}

vec3 FlameCorner(vec2 corner, vec3 side) {
    vAt = vec2(mix(CARD_SIDE.x, CARD_SIDE.y, corner.x), mix(CARD_ENDS.x, CARD_ENDS.y, corner.y));
    vEmber = vec3(-1.0);
    return aBase.xyz + side * vAt.x + aUp.xyz * vAt.y + LeanAt(max(vAt.y, 0.0));
}

// An ember's life, over and over, each from a new place in the fire
vec3 EmberCorner(float id, vec2 corner, vec3 side, vec3 toEye, float height, float pace) {
    vAt = corner * 2.0 - 1.0;
    vEmber = vec3(0.0);
    vec4 h = Hash4(vec2(id, aBase.w * 3.7));
    float life = mix(0.9, 2.3, h.x);
    float lives = uFlameTime / life + h.y;
    float age = fract(lives);
    vec4 k = Hash4(vec2(id + 0.5, mod(floor(lives), 977.0) + aBase.w));
    bool shown = id < uFlameEmbers * float(FLAME_EMBERS) && height > EMBERS_FROM && k.x < 0.7;
    if (!shown) {
        return aBase.xyz;
    }
    float up = 0.25 + 0.5 * k.y + age * (1.1 + 1.9 * k.z) * (1.0 - 0.25 * age);
    float aside = (k.w - 0.5) * 0.7 * (1.0 + 2.0 * age) + sin(uFlameTime * (2.0 + 3.0 * h.z) + h.w * 40.0) * 0.35 * age;
    vec3 into = normalize(cross(side, aUp.xyz)) * length(side);
    float depth = (h.w - 0.5) * 1.2 + sin(uFlameTime * (1.7 + 2.0 * h.y) + h.z * 50.0) * 0.4 * age;
    vec3 center = aBase.xyz + aUp.xyz * up + side * aside + into * depth + LeanAt(min(up, 1.5));

    float radius = mix(0.28, 0.6, k.w * k.w) * sqrt(height / TORCH_HEIGHT) * (1.0 - 0.5 * age);
    vec4 clip = uViewProj * vec4(center, 1.0);
    float pixels = radius * length(vec3(uViewProj[0].y, uViewProj[1].y, uViewProj[2].y)) * uViewport.w * 0.5 /
                   max(clip.w, 1.0);
    float grow = max(1.0, EMBER_MIN_PIXELS / max(pixels, 1e-4));
    float burning = smoothstep(0.0, 0.08, age) * (1.0 - smoothstep(0.45, 1.0, age)) *
                    (0.7 + 0.3 * sin(uFlameTime * 23.0 + h.y * 50.0));
    vEmber = mix(mix(aCore.rgb, vec3(1.0), 0.35), aEdge.rgb * 0.8 + aCore.rgb * 0.2, age) * 2.6 * burning * aUp.w / grow;
    vec3 right = normalize(side), up3 = normalize(cross(toEye, right));
    return center + (right * vAt.x + up3 * vAt.y) * radius * grow * 2.0;
}

void main() {
    int quad = gl_VertexID / 6, v = gl_VertexID % 6;
    vec2 corner = vec2(v == 1 || v == 2 || v == 4 ? 1.0 : 0.0, v == 2 || v == 4 || v == 5 ? 1.0 : 0.0);
    float height = length(aUp.xyz);
    float pace = clamp(sqrt(TORCH_HEIGHT / max(height, 1.0)), 0.45, 1.7);
    vec3 toEye = uEye - (aBase.xyz + aUp.xyz * 0.5);
    vec3 side = SideOf(toEye);
    vSeedAlpha = vec4(aBase.w, aUp.w, length(aRight.xyz) / height, pace);
    vCore = aCore.rgb;
    vDepth = aRight.w;
    vEdge = aEdge.rgb;
    vWorld = quad == 0 ? FlameCorner(corner, side)
                       : EmberCorner(float(quad - 1), corner, side, toEye, height, pace);
    gl_Position = uViewProj * vec4(vWorld, 1.0);
}
)";

// Blended with GL_ONE, GL_ONE_MINUS_SRC_ALPHA: a flame shines far more than it hides, and flames over one another near
// its own brightness rather than adding up past it. Needs kLatticeNoise.
static const char* kFlameFs = R"(
in vec2 vAt;
in vec3 vWorld;
flat in vec4 vSeedAlpha;
flat in vec3 vCore;
flat in vec3 vEdge;
flat in vec3 vEmber;
flat in float vDepth;

uniform sampler2D uOpaqueDepth;
uniform float uSoftOn; // uOpaqueDepth holds the opaque world
uniform float uFlameTime;
uniform float uFlameGlow;
uniform float uFogOn;

layout(location = 0) out vec4 fragColor;
#ifdef FRONT_DEPTH_OUT
layout(location = FRONT_DEPTH_OUT) out vec4 outFrontDepth;
#endif

const float SOFT_DEPTH = 5.0; // World units before a surface over which a flame fades into it

// The part of its card the game's flame fills
const vec2 SHARE = vec2(0.9, 0.82);
const float FOOT = 0.05;

float Turbulence(vec2 p) {
    return LatticeNoise(p) * 0.56 + LatticeNoise(p * 2.13 + 7.3) * 0.29 + LatticeNoise(p * 4.41 + 19.1) * 0.15;
}

float CoarseTurbulence(vec2 p) {
    return LatticeNoise(p) * 0.64 + LatticeNoise(p * 2.13 + 7.3) * 0.36;
}

// The card a flame is drawn on, from half widths and heights to shares of what the flame fills
vec2 InFlame(vec2 at) {
    return (at - vec2(0.0, FOOT)) / SHARE;
}

// Eddies that roll up a flame's sides, larger and slower than the tongues they pull out of it
vec2 Eddies(vec2 at, float seed, float time) {
    vec2 eddy = vec2(at.x * 0.9, at.y * 3.0 - time * 3.99) + seed * vec2(5.3, 1.7);
    return vec2(CoarseTurbulence(eddy), CoarseTurbulence(eddy + 31.7)) - 0.5;
}

const float NOISE_REACH = 0.42; // How far from its middle turbulence strays, but for specks too faint to see

// How hot one sheet of the flame burns at a point, 0 outside it. A flame is a few such sheets, one behind another.
float Sheet(vec2 at, vec2 curl, float seed, float time) {
    // Within its card, which it may not reach the edges of
    float within = (1.0 - smoothstep(1.2, 1.5, at.y)) * (1.0 - smoothstep(1.35, 1.8, abs(at.x))) *
                   smoothstep(-0.07, 0.05, at.y);
    if (within <= 0.0) {
        return 0.0;
    }
    float climb = time * 2.1;
    float y = at.y;
    float free = smoothstep(0.0, 0.8, y); // Held at its foot, and loose further up
    float sway = LatticeNoise(vec2(seed * 3.1, y * 1.5 - climb * 0.75)) - 0.5;
    float x = at.x + sway * 1.2 * free + curl.x * 1.5 * free;
    y += curl.y * 0.38 * free;

    // It leaps and sinks back
    float top = 0.98 + 0.45 * (LatticeNoise(vec2(time * 2.4, seed * 7.0)) - 0.5);
    float rise = y / top;
    float width = 0.72 * pow(clamp(rise * 3.4 + 0.24, 0.0, 1.0), 0.7) * (1.0 - 0.6 * smoothstep(0.15, 1.1, rise));
    float body = 1.0 - abs(x) / width;
    body = body > 0.0 ? 1.0 - (1.0 - body) * (1.0 - body) : body * 1.4;
    float heat = body * 0.78 - 0.95 * smoothstep(0.3, 1.25, rise);
    float tear = mix(0.8, 1.9, smoothstep(0.05, 0.9, rise));
    if (heat + NOISE_REACH * (tear + 0.75) <= 0.0) {
        return 0.0; // No streak reaches this far out
    }

    // Long streaks climb through it. Near the top only the hottest of them still burn, torn off in tongues.
    float streaks = Turbulence(vec2(x * 2.1 + seed * 2.3, y * 1.35 - climb * 1.5)) - 0.5;
    heat += streaks * tear;
    if (heat + NOISE_REACH * 0.75 <= 0.0) {
        return 0.0;
    }
    float fine = CoarseTurbulence(vec2(x * 5.0 - seed, y * 2.6 - climb * 2.1 + curl.x)) - 0.5;
    heat += fine * 0.75;
    // Brighter and darker threads run up inside it
    return max(heat, 0.0) * (1.0 + 1.5 * (streaks * 0.5 + fine)) * within;
}

// Both sheets of a flame, or only the one where many flames burn over one another
float Heat(vec2 card, float seed, float time) {
    vec2 at = InFlame(card);
    vec2 curl = Eddies(at, seed, time);
    float front = Sheet(at, curl, seed, time);
    if (vDepth <= 0.0) {
        return front * 0.86;
    }
    vec2 behind = InFlame(card * vec2(1.15, 0.9) + vec2(0.12, 0.0));
    float back = Sheet(behind, vec2(-curl.y, curl.x), seed + 23.7, time * 0.93 + 3.1) * vDepth;
    return max(front, back) * mix(0.86, 0.72, vDepth) + min(front, back) * 0.5;
}

// From its dim, deep edges to its nearly white heart, in the game's own colors
vec3 FlameColor(float heat) {
    vec3 deep = vEdge * 0.8 + vCore * 0.08;
    vec3 mid = mix(vEdge, vCore, 0.45);
    vec3 bright = mix(vEdge, vCore, 0.68);
    vec3 hot = mix(vCore, vec3(dot(vCore, vec3(0.4, 0.5, 0.1))), 0.3);
    vec3 color = deep * 0.55 * smoothstep(0.0, 0.3, heat);
    color = mix(color, mid * 0.74, smoothstep(0.1, 0.5, heat));
    color = mix(color, bright * 0.88, smoothstep(0.45, 0.95, heat));
    return mix(color, hot * 1.6, smoothstep(0.85, 1.5, heat));
}

// The gas that hasn't caught yet, at the foot of an orange flame
vec3 BlueFoot(float heat, float y) {
    float warm = clamp((vCore.r - vCore.b) * vEdge.r, 0.0, 1.0);
    return vec3(0.02, 0.09, 0.3) * warm * smoothstep(0.02, 0.4, heat) * (1.0 - smoothstep(0.0, 0.16, y));
}

// How far off the opaque world behind it lies
float DepthBehind() {
    return uSoftOn > 0.5 ? LinearDepth(gl_FragCoord.xy, texelFetch(uOpaqueDepth, ivec2(gl_FragCoord.xy), 0).r) : 65504.0;
}

// The air is measured as far as the flame where it hides what is behind, and on to that where it is thin. In between
// it is measured to between the two, or the glow of the air would end in an outline inside the flame.
float AirDepth(float hides, float behind) {
    return 1.0 / mix(1.0 / max(behind, 1.0), gl_FragCoord.w, smoothstep(0.1, 0.8, hides));
}

void WriteFlame(vec3 light, float hides, float behind) {
    light = uFogOn > 0.5 ? mix(light, uFogColor * hides, FogFactor(vWorld)) : light;
    fragColor = vec4(light, hides);
#ifdef FRONT_DEPTH_OUT
    outFrontDepth = vec4(hides > 0.1 ? AirDepth(hides, behind) : 65504.0, 1.0, 0.0, 1.0);
#endif
}

void main() {
    if (vEmber.r >= 0.0) {
        WriteFlame(vEmber * (exp(-4.0 * dot(vAt, vAt)) * uFlameGlow), 0.0, 0.0);
        return;
    }
    float time = uFlameTime * vSeedAlpha.w, seed = vSeedAlpha.x;
    float heat = Heat(vAt, seed, time);
    if (heat <= 0.002) {
        discard;
    }
    // Thin and clear just over what burns, where little of it glows yet
    heat *= mix(0.62, 1.0, smoothstep(0.0, 0.26, vAt.y));
    float behind = DepthBehind();
    float shown = vSeedAlpha.y * smoothstep(0.0, SOFT_DEPTH, behind - 1.0 / gl_FragCoord.w);
    vec3 light = (FlameColor(heat) * uFlameGlow + BlueFoot(heat, vAt.y)) * shown;
    WriteFlame(light, smoothstep(0.03, 0.8, heat) * 0.86 * shown, behind);
}
)";

// The hot air over flames wavers what is seen through it, for kFinalFs with HEAT_SHIMMER. Needs kLavaShimmer, and
// FLAME_HEATS from the backend.
static const char* kFlameShimmer = R"(
uniform int uHeatCount;
uniform vec4 uHeatFoot[FLAME_HEATS];  // Pixel its foot stands at, half its width in pixels, view depth
uniform vec2 uHeatUp[FLAME_HEATS];    // Pixels from its foot to its tip
uniform vec2 uHeatSeed[FLAME_HEATS];  // Tells its ripples from others', and how much of it shows
uniform float uFlameShimmer;
uniform float uFlameTime;

const float FLAME_WAVER = 0.05; // Of the flame's height, how far it shifts what is behind at most

// Where a pixel is seen through the hot air of the flames
vec2 ThroughFlameHeat(vec2 fragCoord) {
    vec2 shift = vec2(0.0);
    float nearest = 1e9;
    for (int i = 0; i < uHeatCount; i++) {
        vec2 from = fragCoord - uHeatFoot[i].xy;
        float height = length(uHeatUp[i]);
        vec2 up = uHeatUp[i] / height;
        float y = dot(from, up) / height;
        float x = dot(from, vec2(up.y, -up.x)) / uHeatFoot[i].z;
        // Its plume widens and cools on the way up
        float spread = 1.0 + 0.45 * y;
        float heat = smoothstep(0.1, 0.7, y) * (1.0 - smoothstep(1.0, 3.2, y)) * (1.0 - smoothstep(0.3, 1.3, abs(x) / spread));
        if (heat <= 0.0) {
            continue;
        }
        vec2 q = vec2(x * 1.3 + uHeatSeed[i].x, y * 4.5 - uFlameTime * 5.0);
        vec2 wave = vec2(LatticeNoise(q), LatticeNoise(q + 31.4)) * 0.6 +
                    vec2(LatticeNoise(q * 2.3 + 11.0), LatticeNoise(q * 2.3 + 53.1)) * 0.4 - 0.5;
        shift += wave * heat * height * FLAME_WAVER * uHeatSeed[i].y;
        nearest = min(nearest, uHeatFoot[i].w);
    }
    if (nearest >= 1e9) {
        return fragCoord;
    }
    vec2 to = clamp(fragCoord + shift * uFlameShimmer, uViewport.xy + 0.5, uViewport.xy + uViewport.zw - 0.5);
    // What stands before the flame is seen as it is, and isn't smeared over what is behind it
    float here = LinearDepth(fragCoord, texelFetch(uFrontDepth, ivec2(fragCoord), 0).r);
    float there = LinearDepth(to, texelFetch(uFrontDepth, ClampPixel(ivec2(to)), 0).r);
    return min(here, there) >= nearest ? to : fragCoord;
}
)";

} // namespace Fast::PostFxShaders
