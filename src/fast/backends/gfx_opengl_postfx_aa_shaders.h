#pragma once

// GLSL for anti-aliasing and the temporal passes: smoothing the effects' grain over frames, TAA, FXAA and sharpening

namespace Fast::PostFxShaders {

// Last frame's view, which the temporal passes follow each pixel back through
static const char* kPreludeTemporal = R"(
uniform mat4 uPrevViewProj; // Last frame's, without its jitter
uniform vec4 uPrevViewport;
uniform vec2 uJitterPixels; // How far this frame's jitter moved the world, in framebuffer pixels
uniform float uHistoryValid;
uniform float uBlend; // Weight of this frame

// The surface the pixel would show without the jitter, which is what the history holds
vec3 UnjitteredWorld(vec2 fragCoord, float depth) {
    return Unproject(fragCoord + uJitterPixels, FiniteDepth(depth));
}

// Where last frame drew a world position, and its view depth there; false if off last frame's view. The sky moves
// only with the camera's turn, as a point at the far plane would.
bool PrevPixel(vec3 world, bool sky, out vec2 pix, out float prevDepth) {
    vec4 prev = uPrevViewProj * vec4(sky ? world - uEye : world, sky ? 0.0 : 1.0);
    prevDepth = prev.w;
    pix = (prev.xy / max(prev.w, 1e-4) * 0.5 + 0.5) * uPrevViewport.zw + uPrevViewport.xy;
    return prev.w > 1e-4 && all(greaterThanEqual(pix, uPrevViewport.xy)) &&
           all(lessThan(pix, uPrevViewport.xy + uPrevViewport.zw));
}
)";

// Blends half resolution terms with their last frames. Each texel is followed back to where the camera saw its surface
// last frame; history that showed another surface there, or that strays outside what the texel's neighbors show now,
// is let go. TERMS is how many targets they span. With LIGHTING they are the lighting pass's: the first one's alpha
// holds each texel's view depth, the sky's texels hold fixed values, and uTermUsed says which of the rest the composite
// reads. Otherwise (the fog) the view depth is kept in a target of its own after the terms.
static const char* kSmoothTermsFs = R"(
uniform sampler2D uSceneDepth;
uniform sampler2D uTerm0;
uniform sampler2D uHistory0;
#ifdef LIGHTING
uniform sampler2D uTerm1;
uniform sampler2D uTerm2;
uniform sampler2D uTerm3;
uniform sampler2D uHistory1;
uniform sampler2D uHistory2;
uniform sampler2D uHistory3;
uniform bvec3 uTermUsed; // Terms 1 to 3: bounce light, local light shadows, window light
#else
uniform sampler2D uHistoryDepth;
#endif

layout(location = 0) out vec4 outTerm0;
#ifdef LIGHTING
layout(location = 1) out vec4 outTerm1;
layout(location = 2) out vec4 outTerm2;
layout(location = 3) out vec4 outTerm3;
#else
layout(location = 1) out vec4 outDepth;
#endif

const float SAME_SURFACE = 0.04;     // Share of its view depth a surface may have moved and still be the same one
const float SAME_SURFACE_MIN = 2.0;  // ...or this far, close to the camera
const float SKY_HISTORY = SKY_VIEW_DEPTH * 0.99; // History at least this deep saw the sky
const float MIN_HISTORY_WEIGHT = 0.05; // Share of the bilinear footprint that must have seen the same surface

// Terms the composite doesn't read are left at zero
void FetchTerms(ivec2 q, out vec4 t[TERMS]) {
    t[0] = texelFetch(uTerm0, q, 0);
#ifdef LIGHTING
    t[1] = t[2] = t[3] = vec4(0.0);
    if (uTermUsed.x) {
        t[1] = texelFetch(uTerm1, q, 0);
    }
    if (uTermUsed.y) {
        t[2] = texelFetch(uTerm2, q, 0);
    }
    if (uTermUsed.z) {
        t[3] = texelFetch(uTerm3, q, 0);
    }
#endif
}

// The history's first term at q, and the view depth it was kept at
float FetchHistoryDepth(ivec2 q, out vec4 first) {
    first = texelFetch(uHistory0, q, 0);
#ifdef LIGHTING
    return first.a;
#else
    return texelFetch(uHistoryDepth, q, 0).r;
#endif
}

// The rest of the history's terms at q
void FetchHistoryRest(ivec2 q, inout vec4 t[TERMS]) {
#ifdef LIGHTING
    t[1] = t[2] = t[3] = vec4(0.0);
    if (uTermUsed.x) {
        t[1] = texelFetch(uHistory1, q, 0);
    }
    if (uTermUsed.y) {
        t[2] = texelFetch(uHistory2, q, 0);
    }
    if (uTermUsed.z) {
        t[3] = texelFetch(uHistory3, q, 0);
    }
#endif
}

// Last frame's terms where full resolution pixel p's surface was, bilinear over the texels that saw the same surface.
// False when none did.
bool Reproject(ivec2 p, float depth, out vec4 history[TERMS]) {
    bool sky = IsSky(depth);
    vec2 pix;
    float prevDepth;
    if (!PrevPixel(UnjitteredWorld(vec2(p) + 0.5, depth), sky, pix, prevDepth)) {
        return false;
    }
    float expected = sky ? SKY_VIEW_DEPTH : prevDepth;
    float tolerance = max(expected * SAME_SURFACE, SAME_SURFACE_MIN);
    // Half resolution texel q was shaded at full resolution pixel 2q
    ivec2 last = textureSize(uTerm0, 0) - 1;
    vec2 f = (pix - 0.5) * 0.5;
    ivec2 base = ivec2(floor(f));
    vec2 t = f - vec2(base);
    vec4 sum[TERMS];
    for (int i = 0; i < TERMS; i++) {
        sum[i] = vec4(0.0);
    }
    float wSum = 0.0;
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 2; x++) {
            ivec2 q = clamp(base + ivec2(x, y), ivec2(0), last);
            vec4 h[TERMS];
            float hz = FetchHistoryDepth(q, h[0]);
            bool same = sky ? hz >= SKY_HISTORY : abs(hz - expected) <= tolerance;
            float w = same ? (x == 0 ? 1.0 - t.x : t.x) * (y == 0 ? 1.0 - t.y : t.y) : 0.0;
            if (w > 0.0) {
                FetchHistoryRest(q, h);
                for (int i = 0; i < TERMS; i++) {
                    sum[i] += h[i] * w;
                }
                wSum += w;
            }
        }
    }
    if (wSum < MIN_HISTORY_WEIGHT) {
        return false;
    }
    for (int i = 0; i < TERMS; i++) {
        history[i] = sum[i] / wSum;
    }
    return true;
}

// The history, held to the range texel q's neighbors span now, blended with this frame's terms
void BlendHistory(ivec2 q, vec4 current[TERMS], vec4 history[TERMS], out vec4 result[TERMS]) {
    vec4 lo[TERMS] = current;
    vec4 hi[TERMS] = current;
    ivec2 last = textureSize(uTerm0, 0) - 1;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            if (x == 0 && y == 0) {
                continue;
            }
            vec4 n[TERMS];
            FetchTerms(clamp(q + ivec2(x, y), ivec2(0), last), n);
            for (int i = 0; i < TERMS; i++) {
                lo[i] = min(lo[i], n[i]);
                hi[i] = max(hi[i], n[i]);
            }
        }
    }
    for (int i = 0; i < TERMS; i++) {
        result[i] = mix(clamp(history[i], lo[i], hi[i]), current[i], uBlend);
    }
}

void WriteTerms(vec4 result[TERMS], ivec2 p, float depth) {
    outTerm0 = result[0];
#ifdef LIGHTING
    outTerm1 = result[1];
    outTerm2 = result[2];
    outTerm3 = result[3];
#else
    outDepth = vec4(IsSky(depth) ? SKY_VIEW_DEPTH : min(LinearDepth(vec2(p) + 0.5, depth), SKY_VIEW_DEPTH));
#endif
}

void main() {
    ivec2 q = ivec2(gl_FragCoord.xy);
    ivec2 p = min(q * 2, ivec2(uTexSize) - 1);
    vec4 current[TERMS];
    FetchTerms(q, current);
    float depth = texelFetch(uSceneDepth, p, 0).r;
    bool fixedSky = false;
#ifdef LIGHTING
    // No history changes the sky's fixed values
    fixedSky = IsSky(depth);
#endif
    vec4 result[TERMS] = current;
    vec4 history[TERMS];
    if (!fixedSky && uHistoryValid > 0.5 && !OutsideViewport(vec2(p) + 0.5) && Reproject(p, depth, history)) {
        BlendHistory(q, current, history, result);
    }
#ifdef LIGHTING
    result[0].a = current[0].a; // This frame's view depth
#endif
    WriteTerms(result, p, depth);
}
)";

// kSmoothTermsFs as each smoothing program is compiled
static const char* kSmoothLightingDefines = "#define TERMS 4\n#define LIGHTING 1\n";
static const char* kSmoothFogDefines = "#define TERMS 1\n";

// Temporal anti-aliasing. The world was drawn a sub-pixel apart from last frame, so blending each pixel with where its
// surface was last frame gathers many samples of it over a few frames. Only the camera's motion is known, so the
// history is clipped to the spread of colors around the pixel now, which keeps moving actors from smearing.
// A pixel that has shown the same surface for several frames is held more loosely and gathers more frames, or details
// smaller than a pixel, which some jitters miss, would be clipped away on those frames and flicker with the camera
// still.
static const char* kTaaFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uSceneDepth;
uniform sampler2D uHistory0;       // a: how steady the pixel has been
uniform sampler2D uHistorySurface; // r: view depth of the nearest surface around each pixel, g: what was drawn over it
uniform sampler2D uOpaqueImage;    // The lit opaque world, before anything was drawn over it
uniform sampler2D uWorldImage;     // ...and after
uniform float uOpaqueImageValid;
uniform sampler2D uGBufferMotion;  // rg: where an actor's surface was last frame less where it is, as this frame's
                                   // camera sees both, in clip units
uniform float uMotionValid;

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec4 outSurface;

const float CLIP_SIGMAS = 1.0;        // How far from the neighbors' mean color the history may stray, in deviations
const float STEADY_CLIP_SIGMAS = 3.0; // ...on a steady pixel while the camera holds still
const float STEADY_BLEND = 0.05;      // Weight of this frame on a steady pixel while the camera holds still
const float STEADY_FRAMES = 8.0;      // Frames of the same surface before a pixel is steady
const float SAME_SURFACE = 0.01;      // Share of its view depth a surface may move by and still be the same one
const float SLOPE_ALLOWANCE = 1.5;    // ...plus this many times its own slope across a pixel
const float DRAWN_OVER_CHANGE = 3.0 / 255.0; // Change in what is drawn over a surface that is still the same
const float STILL_MOTION = 0.25;      // Pixels the camera may move the image by and still count as holding still
const float MOVING_MOTION = 1.0;      // ...and by which it counts as moving
const float FILTER_FALLOFF = 2.29;    // Of the filtered color's weights with distance: close to Blackman-Harris
const float STILL_SURFACE = 1e-4;     // Squared pixels a surface may move by and still count as standing still

// Bright pixels weigh less, so a lone highlight doesn't flicker as the jitter crosses it. Undone by Expand.
vec3 Compress(vec3 c) {
    return c / (1.0 + Luma(c));
}

vec3 Expand(vec3 c) {
    return c / max(1.0 - Luma(c), 1e-4);
}

// Brightness apart from color, so the history is held to the neighbors' spread along each
vec3 ToYCoCg(vec3 c) {
    return vec3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b, 0.5 * c.r - 0.5 * c.b, -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);
}

vec3 FromYCoCg(vec3 c) {
    return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z);
}

// Catmull-Rom filtered history, which stays sharp as it is resampled frame after frame. Five bilinear taps: the
// corners weigh too little to be worth theirs.
vec3 SampleHistory(vec2 pix) {
    vec2 size = vec2(textureSize(uHistory0, 0));
    vec2 pos = pix - 0.5;
    vec2 c = floor(pos);
    vec2 f = pos - c;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    vec2 w3 = f * f * (-0.5 + 0.5 * f);
    vec2 w12 = w1 + w2;
    vec2 t0 = (c - 0.5) / size;
    vec2 t12 = (c + 0.5 + w2 / w12) / size;
    vec2 t3 = (c + 2.5) / size;
    vec3 sum = textureLod(uHistory0, vec2(t12.x, t0.y), 0.0).rgb * w12.x * w0.y;
    sum += textureLod(uHistory0, vec2(t0.x, t12.y), 0.0).rgb * w0.x * w12.y;
    sum += textureLod(uHistory0, t12, 0.0).rgb * w12.x * w12.y;
    sum += textureLod(uHistory0, vec2(t3.x, t12.y), 0.0).rgb * w3.x * w12.y;
    sum += textureLod(uHistory0, vec2(t12.x, t3.y), 0.0).rgb * w12.x * w3.y;
    float wSum = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(sum / wSum, 0.0);
}

// Pulls h toward the box's center until it lies inside it
vec3 ClipToBox(vec3 h, vec3 center, vec3 extent) {
    vec3 d = h - center;
    vec3 unit = abs(d) / max(extent, vec3(1e-5));
    float m = max(unit.x, max(unit.y, unit.z));
    return m > 1.0 ? center + d / m : h;
}

// The colors around a pixel, in the space the history is blended in
struct Neighborhood {
    vec3 center;   // This frame's color at the pixel
    vec3 filtered; // ...at the pixel's center without the jitter
    vec3 mean;
    vec3 sigma;
    vec3 lo;
    vec3 hi;
    float nearest;      // Depth of the nearest surface among them, whose motion edges follow
    ivec2 nearestPixel; // ...and where it is
};

// The filtered color weighs the samples by their distance from the unjittered center, so a detail smaller than a pixel
// fades in and out over the jitters instead of popping
Neighborhood GatherNeighborhood(ivec2 p) {
    Neighborhood n;
    vec3 m1 = vec3(0.0), m2 = vec3(0.0), weighted = vec3(0.0);
    float wSum = 0.0;
    n.lo = vec3(1e9);
    n.hi = vec3(-1e9);
    n.nearest = 1.0;
    n.nearestPixel = p;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            ivec2 s = ClampPixel(p + ivec2(x, y));
            vec3 c = ToYCoCg(Compress(texelFetch(uSceneColor, s, 0).rgb));
            if (x == 0 && y == 0) {
                n.center = c;
            }
            vec2 d = vec2(x, y) + uJitterPixels;
            float w = exp(-FILTER_FALLOFF * dot(d, d));
            weighted += c * w;
            wSum += w;
            m1 += c;
            m2 += c * c;
            n.lo = min(n.lo, c);
            n.hi = max(n.hi, c);
            float depth = texelFetch(uSceneDepth, s, 0).r;
            if (depth < n.nearest) {
                n.nearest = depth;
                n.nearestPixel = s;
            }
        }
    }
    n.filtered = weighted / wSum;
    n.mean = m1 / 9.0;
    n.sigma = sqrt(max(m2 / 9.0 - n.mean * n.mean, 0.0));
    return n;
}

// Fetched again rather than kept from GatherNeighborhood, which costs less than holding them in registers
float ViewDepthAt(ivec2 q) {
    q = ClampPixel(q);
    return LinearDepth(vec2(q) + 0.5, texelFetch(uSceneDepth, q, 0).r);
}

// The pixel shows the surface the history saw there, away from any edge in depth. Allows for the surface's own slope
// across a pixel, taken on whichever side is flatter so an edge doesn't count, as the jitter shifts it.
bool SameSurface(ivec2 p, float nearest, float prevDepth, float expected) {
    float c = ViewDepthAt(p);
    float slope = min(abs(c - ViewDepthAt(p - ivec2(1, 0))), abs(ViewDepthAt(p + ivec2(1, 0)) - c)) +
                  min(abs(c - ViewDepthAt(p - ivec2(0, 1))), abs(ViewDepthAt(p + ivec2(0, 1)) - c));
    float tolerance = SAME_SURFACE * expected + SLOPE_ALLOWANCE * slope;
    bool nearEdge = c - LinearDepth(vec2(p) + 0.5, nearest) > tolerance;
    return !nearEdge && abs(prevDepth - expected) <= tolerance;
}

// How far the surface at p moved back toward where it was last frame, in pixels: an actor's, as the rooms stay put
vec2 SurfaceMotion(ivec2 p) {
    return uMotionValid > 0.5 ? texelFetch(uGBufferMotion, p, 0).rg * 0.5 * uViewport.zw : vec2(0.0);
}

// How much was drawn over the opaque world here, after it was lit: water, flames, particles, glows
float DrawnOver(ivec2 p) {
    return Luma(texelFetch(uWorldImage, p, 0).rgb) - Luma(texelFetch(uOpaqueImage, p, 0).rgb);
}

// The surface whose history the pixel takes, without the jitter. Water lies over the ground the depth holds, so a
// pixel showing it is followed back along the water's surface.
vec3 HistorySurface(vec2 fragCoord, float nearest, inout bool sky, out bool water) {
    vec3 world = UnjitteredWorld(fragCoord, nearest);
    vec3 dir = normalize(world - uEye);
    int plane;
    // The water's surface is in the depth itself, a hair nearer than the plane where it rounds
    float waterDistance = WaterDistance(dir, sky ? 1e30 : distance(world, uEye) + 1.0, plane);
    water = plane >= 0;
    if (water) {
        sky = false;
        return uEye + dir * waterDistance;
    }
    return world;
}

// How steady the pixel at p is, from 0 to 1, given its history at q. Steadiness builds over frames of the same surface,
// so a pixel an actor has just crossed is held tightly until what it saw before has left its history. What is drawn
// over the surface lies outside the depth, so it is only steady while it stays as it was: a flame or a ripple changes
// from frame to frame, a still glow doesn't. Without the opaque image to tell, nothing is steady.
float Steadiness(ivec2 p, float nearest, ivec2 q, float drawnOver, float expected) {
    vec2 prevSurface = texelFetch(uHistorySurface, q, 0).rg;
    bool overSteady = uOpaqueImageValid > 0.5 && abs(drawnOver - prevSurface.g) <= DRAWN_OVER_CHANGE;
    if (!overSteady || !SameSurface(p, nearest, prevSurface.r, expected)) {
        return 0.0;
    }
    return min(texelFetch(uHistory0, q, 0).a + 1.0 / STEADY_FRAMES, 1.0);
}

// Within the neighbors' spread around their mean, and unless held loosely never past the range they cover
vec3 ClipHistory(vec3 history, Neighborhood n, float loose) {
    vec3 extent = n.sigma * mix(CLIP_SIGMAS, STEADY_CLIP_SIGMAS, loose);
    vec3 lo = n.mean - extent, hi = n.mean + extent;
    lo = mix(max(lo, n.lo), lo, loose);
    hi = mix(min(hi, n.hi), hi, loose);
    return ClipToBox(history, (lo + hi) * 0.5, (hi - lo) * 0.5);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    Neighborhood n = GatherNeighborhood(p);
    bool sky = IsSky(n.nearest);
    bool water;
    vec3 world = HistorySurface(gl_FragCoord.xy, n.nearest, sky, water);
    float drawnOver = DrawnOver(p);
    outSurface = vec4(sky ? 0.0 : Project(world).w, drawnOver, 0.0, 0.0);
    // An actor is followed back to where it was, which held the history its pixels take: where it lay on screen, at
    // about the depth it has now. Its surface is never held loosely while it moves: what an animation does within a
    // pixel only blurs.
    vec2 motion = sky || water ? vec2(0.0) : SurfaceMotion(n.nearestPixel);
    bool moving = dot(motion, motion) > STILL_SURFACE;
    vec3 prevWorld = moving ? UnjitteredWorld(gl_FragCoord.xy + motion, n.nearest) : world;
    vec2 pix;
    float prevDepth;
    if (uHistoryValid < 0.5 || OutsideViewport(gl_FragCoord.xy) || !PrevPixel(prevWorld, sky, pix, prevDepth)) {
        fragColor = vec4(texelFetch(uSceneColor, p, 0).rgb, 0.0);
        return;
    }

    float steady = sky || water || moving ? 0.0 : Steadiness(p, n.nearest, ivec2(pix), drawnOver, prevDepth);
    // Only while the camera holds still: in motion the image is soft enough, and the history is resampled each frame
    // and soon blurs if held loosely
    float still = 1.0 - smoothstep(STILL_MOTION, MOVING_MOTION, length(pix - gl_FragCoord.xy));
    float loose = steady * still;
    vec3 history = ClipHistory(ToYCoCg(Compress(SampleHistory(pix))), n, loose);
    vec3 current = mix(n.center, n.filtered, still);
    vec3 result = mix(history, current, mix(uBlend, STEADY_BLEND, loose));
    fragColor = vec4(Expand(FromYCoCg(result)), steady);
}
)";

// FXAA: finds edges by the contrast between a pixel and its neighbors, follows each edge to its ends, and blends the
// pixel with its neighbor across the edge by how near it lies to the end of the step. Edges thinner than a pixel are
// blended by how far the pixel stands out from its neighborhood.
static const char* kFxaaFs = R"(
uniform sampler2D uSceneColor;

out vec4 fragColor;

const float EDGE_THRESHOLD = 0.125;      // Contrast that counts as an edge, relative to the brightest neighbor
const float EDGE_THRESHOLD_MIN = 0.0312; // ...and at least this much, so dark noise is left alone
const float SUBPIXEL = 0.75;             // How much edges thinner than a pixel are blended
const int SEARCH_STEPS = 10;
const float STEP_SIZES[SEARCH_STEPS] = float[](1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 8.0);

float LumaAt(ivec2 p) {
    return Luma(texelFetch(uSceneColor, ClampPixel(p), 0).rgb);
}

float LumaAt(vec2 uv) {
    return Luma(textureLod(uSceneColor, uv, 0.0).rgb);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 color = texelFetch(uSceneColor, p, 0).rgb;
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(color, 1.0);
        return;
    }
    fragColor = vec4(Output(color), 1.0);
    vec2 texel = 1.0 / uTexSize;
    vec2 uv = gl_FragCoord.xy * texel;

    float m = Luma(color);
    float n = LumaAt(p + ivec2(0, 1)), s = LumaAt(p + ivec2(0, -1));
    float e = LumaAt(p + ivec2(1, 0)), w = LumaAt(p + ivec2(-1, 0));
    float hi = max(m, max(max(n, s), max(e, w)));
    float lo = min(m, min(min(n, s), min(e, w)));
    float range = hi - lo;
    if (range < max(EDGE_THRESHOLD_MIN, hi * EDGE_THRESHOLD)) {
        return;
    }
    float ne = LumaAt(p + ivec2(1, 1)), nw = LumaAt(p + ivec2(-1, 1));
    float se = LumaAt(p + ivec2(1, -1)), sw = LumaAt(p + ivec2(-1, -1));

    // How far the pixel stands out from its neighborhood, for edges thinner than a pixel
    float average = (2.0 * (n + s + e + w) + ne + nw + se + sw) / 12.0;
    float subpixel = smoothstep(0.0, 1.0, clamp(abs(average - m) / range, 0.0, 1.0));
    subpixel = subpixel * subpixel * SUBPIXEL;

    // A horizontal edge changes most going up or down
    float horizontal = abs(n + s - 2.0 * m) * 2.0 + abs(ne + se - 2.0 * e) + abs(nw + sw - 2.0 * w);
    float vertical = abs(e + w - 2.0 * m) * 2.0 + abs(ne + nw - 2.0 * n) + abs(se + sw - 2.0 * s);
    bool isHorizontal = horizontal >= vertical;

    // Which side of the pixel the edge lies on
    float positive = isHorizontal ? n : e;
    float negative = isHorizontal ? s : w;
    float stepLength = isHorizontal ? texel.y : texel.x;
    float across = positive;
    float gradient = abs(positive - m);
    if (abs(negative - m) > gradient) {
        across = negative;
        gradient = abs(negative - m);
        stepLength = -stepLength;
    }

    // Walk both ways along the edge, half a pixel toward it, until its contrast ends
    vec2 along = isHorizontal ? vec2(texel.x, 0.0) : vec2(0.0, texel.y);
    vec2 onEdge = uv + (isHorizontal ? vec2(0.0, stepLength) : vec2(stepLength, 0.0)) * 0.5;
    float edgeLuma = (m + across) * 0.5;
    float threshold = gradient * 0.25;
    vec2 uvP = onEdge + along, uvN = onEdge - along;
    float dP = LumaAt(uvP) - edgeLuma, dN = LumaAt(uvN) - edgeLuma;
    bool doneP = abs(dP) >= threshold, doneN = abs(dN) >= threshold;
    for (int i = 1; i < SEARCH_STEPS && !(doneP && doneN); i++) {
        if (!doneP) {
            uvP += along * STEP_SIZES[i];
            dP = LumaAt(uvP) - edgeLuma;
            doneP = abs(dP) >= threshold;
        }
        if (!doneN) {
            uvN -= along * STEP_SIZES[i];
            dN = LumaAt(uvN) - edgeLuma;
            doneN = abs(dN) >= threshold;
        }
    }

    // Blend by how near the pixel lies to the end the step starts from, which is the end whose contrast runs the
    // other way from the pixel's
    float distP = isHorizontal ? uvP.x - uv.x : uvP.y - uv.y;
    float distN = isHorizontal ? uv.x - uvN.x : uv.y - uvN.y;
    bool nearerP = distP < distN;
    float nearestEnd = min(distP, distN);
    bool pixelDarker = m < edgeLuma;
    bool stepEnd = ((nearerP ? dP : dN) < 0.0) != pixelDarker;
    float edgeBlend = stepEnd ? 0.5 - nearestEnd / (distP + distN) : 0.0;
    float blend = max(edgeBlend, subpixel);

    vec2 offset = (isHorizontal ? vec2(0.0, stepLength) : vec2(stepLength, 0.0)) * blend;
    fragColor = vec4(Output(textureLod(uSceneColor, uv + offset, 0.0).rgb), 1.0);
}
)";

// Contrast-adaptive sharpening: each pixel is pushed away from its four neighbors, more where the neighborhood is flat
// and less where it already has contrast, so edges don't ring
static const char* kSharpenFs = R"(
uniform sampler2D uSceneColor;
uniform float uSharpness; // 0 to 1

out vec4 fragColor;

// How hard the four neighbors are pushed away from, as the denominator of their weight: at no sharpness and at full
const float SOFTEST = 8.0;
const float SHARPEST = 5.0;

vec3 At(ivec2 p) {
    return texelFetch(uSceneColor, ClampPixel(p), 0).rgb;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 c = texelFetch(uSceneColor, p, 0).rgb;
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(c, 1.0);
        return;
    }
    vec3 n = At(p + ivec2(0, 1)), s = At(p + ivec2(0, -1));
    vec3 e = At(p + ivec2(1, 0)), w = At(p + ivec2(-1, 0));
    vec3 ne = At(p + ivec2(1, 1)), nw = At(p + ivec2(-1, 1));
    vec3 se = At(p + ivec2(1, -1)), sw = At(p + ivec2(-1, -1));

    // Soft minimum and maximum: the cross's plus the whole neighborhood's, so a lone corner counts for less
    vec3 crossMin = min(c, min(min(n, s), min(e, w)));
    vec3 crossMax = max(c, max(max(n, s), max(e, w)));
    vec3 lo = crossMin + min(crossMin, min(min(ne, nw), min(se, sw)));
    vec3 hi = crossMax + max(crossMax, max(max(ne, nw), max(se, sw)));
    lo = clamp(lo, 0.0, 2.0);
    hi = clamp(hi, 0.0, 2.0);

    // How much room is left before the neighborhood clips at black or white, which is how hard it may be sharpened
    vec3 amount = sqrt(clamp(min(lo, 2.0 - hi) / max(hi, vec3(1e-4)), 0.0, 1.0));
    vec3 weight = amount * (-1.0 / mix(SOFTEST, SHARPEST, uSharpness));
    vec3 result = (c + (n + s + e + w) * weight) / (1.0 + 4.0 * weight);
    fragColor = vec4(Output(max(result, 0.0)), 1.0);
}
)";

} // namespace Fast::PostFxShaders
