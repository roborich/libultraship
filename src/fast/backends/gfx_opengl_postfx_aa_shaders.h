#pragma once

// GLSL for anti-aliasing and the temporal passes: smoothing the effects' grain over frames, TAA, FXAA and sharpening

namespace Fast::PostFxShaders {

// Blends half resolution terms (the lighting's, or the fog's) with their last frames. Each texel is followed back to
// where the camera saw its surface last frame; history that showed another surface there, or that strays outside
// what the texel's neighbors show now, is let go. TERMS is how many targets they span. With DEPTH_IN_ALPHA, the first
// one's alpha holds each texel's view depth; otherwise it is kept in a target of its own after the terms.
static const char* kSmoothTermsFs = R"(
uniform sampler2D uSceneDepth;
uniform sampler2D uTerm0;
uniform sampler2D uHistory0;
#if TERMS > 1
uniform sampler2D uTerm1;
uniform sampler2D uTerm2;
uniform sampler2D uTerm3;
uniform sampler2D uHistory1;
uniform sampler2D uHistory2;
uniform sampler2D uHistory3;
#endif
#ifndef DEPTH_IN_ALPHA
uniform sampler2D uHistoryDepth;
#endif
uniform mat4 uPrevViewProj; // Last frame's, without its jitter
uniform vec4 uPrevViewport;
uniform vec2 uJitterPixels; // How far this frame's jitter moved the world, in framebuffer pixels
uniform float uHistoryValid;
uniform float uBlend; // Weight of this frame

layout(location = 0) out vec4 outTerm0;
#if TERMS > 1
layout(location = 1) out vec4 outTerm1;
layout(location = 2) out vec4 outTerm2;
layout(location = 3) out vec4 outTerm3;
#else
layout(location = 1) out vec4 outDepth;
#endif

const float SKY_VIEW_DEPTH = 60000.0; // As the lighting pass stores the sky's
const float SAME_SURFACE = 0.04;      // Share of its view depth a surface may have moved and still be the same one

void FetchTerms(ivec2 q, out vec4 t[TERMS]) {
    t[0] = texelFetch(uTerm0, q, 0);
#if TERMS > 1
    t[1] = texelFetch(uTerm1, q, 0);
    t[2] = texelFetch(uTerm2, q, 0);
    t[3] = texelFetch(uTerm3, q, 0);
#endif
}

void FetchHistory(ivec2 q, out vec4 t[TERMS]) {
    t[0] = texelFetch(uHistory0, q, 0);
#if TERMS > 1
    t[1] = texelFetch(uHistory1, q, 0);
    t[2] = texelFetch(uHistory2, q, 0);
    t[3] = texelFetch(uHistory3, q, 0);
#endif
}

float HistoryDepth(ivec2 q) {
#ifdef DEPTH_IN_ALPHA
    return texelFetch(uHistory0, q, 0).a;
#else
    return texelFetch(uHistoryDepth, q, 0).r;
#endif
}

bool InPrevViewport(vec2 pix) {
    return all(greaterThanEqual(pix, uPrevViewport.xy)) && all(lessThan(pix, uPrevViewport.xy + uPrevViewport.zw));
}

// Last frame's terms where full resolution pixel p's surface was, bilinear over the texels that saw the same surface.
// False when none did.
bool Reproject(ivec2 p, float depth, float viewZ, out vec4 history[TERMS]) {
    bool sky = IsSky(depth);
    // The sky moves only with the camera's turn, as a point at the far plane would
    // The surface the pixel would show without the jitter, which is what the history holds
    vec3 world = Unproject(vec2(p) + 0.5 + uJitterPixels, min(depth, 0.5 + 0.4999 * DEPTH_SCALE));
    vec4 prev = uPrevViewProj * vec4(sky ? world - uEye : world, sky ? 0.0 : 1.0);
    if (prev.w <= 1e-4) {
        return false;
    }
    vec2 pix = (prev.xy / prev.w * 0.5 + 0.5) * uPrevViewport.zw + uPrevViewport.xy;
    if (!InPrevViewport(pix)) {
        return false;
    }
    float expected = sky ? SKY_VIEW_DEPTH : prev.w;
    // Half resolution texel q was shaded at full resolution pixel 2q
    ivec2 halfSize = textureSize(uTerm0, 0);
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
            ivec2 q = clamp(base + ivec2(x, y), ivec2(0), halfSize - 1);
            float hz = HistoryDepth(q);
            bool same = sky ? hz >= SKY_VIEW_DEPTH * 0.99 : abs(hz - expected) <= max(expected * SAME_SURFACE, 2.0);
            float w = same ? (x == 0 ? 1.0 - t.x : t.x) * (y == 0 ? 1.0 - t.y : t.y) : 0.0;
            if (w > 0.0) {
                vec4 h[TERMS];
                FetchHistory(q, h);
                for (int i = 0; i < TERMS; i++) {
                    sum[i] += h[i] * w;
                }
                wSum += w;
            }
        }
    }
    if (wSum < 0.05) {
        return false;
    }
    for (int i = 0; i < TERMS; i++) {
        history[i] = sum[i] / wSum;
    }
    return true;
}

void main() {
    ivec2 q = ivec2(gl_FragCoord.xy);
    ivec2 p = min(q * 2, ivec2(uTexSize) - 1);
    vec4 current[TERMS];
    FetchTerms(q, current);
    float depth = texelFetch(uSceneDepth, p, 0).r;
    float viewZ = IsSky(depth) ? SKY_VIEW_DEPTH : min(LinearDepth(vec2(p) + 0.5, depth), SKY_VIEW_DEPTH);

    vec4 result[TERMS];
    for (int i = 0; i < TERMS; i++) {
        result[i] = current[i];
    }
    vec4 history[TERMS];
    if (uHistoryValid > 0.5 && !OutsideViewport(vec2(p) + 0.5) && Reproject(p, depth, viewZ, history)) {
        // The range this frame's neighbors span, which the history is held to
        vec4 lo[TERMS], hi[TERMS];
        for (int i = 0; i < TERMS; i++) {
            lo[i] = current[i];
            hi[i] = current[i];
        }
        ivec2 halfSize = textureSize(uTerm0, 0);
        for (int y = -1; y <= 1; y++) {
            for (int x = -1; x <= 1; x++) {
                vec4 n[TERMS];
                FetchTerms(clamp(q + ivec2(x, y), ivec2(0), halfSize - 1), n);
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

#ifdef DEPTH_IN_ALPHA
    result[0].a = current[0].a;
#endif
    outTerm0 = result[0];
#if TERMS > 1
    outTerm1 = result[1];
    outTerm2 = result[2];
    outTerm3 = result[3];
#else
    outDepth = vec4(viewZ);
#endif
}
)";

// Temporal anti-aliasing. The world was drawn a sub-pixel apart from last frame, so blending each pixel with where its
// surface was last frame gathers many samples of it over a few frames. Only the camera's motion is known, so the
// history is clipped to the spread of colors around the pixel now, which keeps moving actors from smearing.
// A pixel that has shown the same surface for several frames is held more loosely and gathers more frames, or details
// smaller than a pixel, which some jitters miss, would be clipped away on those frames and flicker with the camera still.
static const char* kTaaFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uSceneDepth;
uniform sampler2D uHistory0;     // a: how steady the pixel has been
uniform sampler2D uHistoryDepth; // r: view depth of the nearest surface around each pixel, g: what was drawn over it
uniform sampler2D uOpaqueImage;  // The lit opaque world, before anything was drawn over it
uniform sampler2D uWorldImage;   // ...and after
uniform float uOpaqueImageValid;
uniform mat4 uPrevViewProj; // Last frame's, without its jitter
uniform vec4 uPrevViewport;
uniform vec2 uJitterPixels; // How far this frame's jitter moved the world, in framebuffer pixels
uniform float uHistoryValid;
uniform float uBlend; // Weight of this frame

layout(location = 0) out vec4 fragColor;
layout(location = 1) out vec4 outDepth;

const float CLIP_SIGMAS = 1.0;        // How far from the neighbors' mean color the history may stray, in deviations
const float STEADY_CLIP_SIGMAS = 3.0; // ...on a steady pixel while the camera holds still
const float STEADY_BLEND = 0.05;      // Weight of this frame on a steady pixel while the camera holds still
const float STEADY_FRAMES = 8.0;      // Frames of the same surface before a pixel is steady
const float SAME_SURFACE = 0.01;      // Share of its view depth a surface may move by and still be the same one
const float DRAWN_OVER_CHANGE = 3.0 / 255.0; // Change in what is drawn over a surface that is still the same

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
    float nearest; // Depth of the nearest surface among them, whose motion edges follow
};

// The filtered color is the samples around the center weighted by their distance from it (a Gaussian close to
// Blackman-Harris), so a detail smaller than a pixel fades in and out over the jitters instead of popping
Neighborhood GatherNeighborhood(ivec2 p) {
    Neighborhood n;
    ivec2 last = ivec2(uTexSize) - 1;
    vec3 m1 = vec3(0.0), m2 = vec3(0.0), weighted = vec3(0.0);
    float wSum = 0.0;
    n.lo = vec3(1e9);
    n.hi = vec3(-1e9);
    n.nearest = 1.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            ivec2 s = clamp(p + ivec2(x, y), ivec2(0), last);
            vec3 c = ToYCoCg(Compress(texelFetch(uSceneColor, s, 0).rgb));
            if (x == 0 && y == 0) {
                n.center = c;
            }
            vec2 d = vec2(x, y) + uJitterPixels;
            float w = exp(-2.29 * dot(d, d));
            weighted += c * w;
            wSum += w;
            m1 += c;
            m2 += c * c;
            n.lo = min(n.lo, c);
            n.hi = max(n.hi, c);
            n.nearest = min(n.nearest, texelFetch(uSceneDepth, s, 0).r);
        }
    }
    n.filtered = weighted / wSum;
    n.mean = m1 / 9.0;
    n.sigma = sqrt(max(m2 / 9.0 - n.mean * n.mean, 0.0));
    return n;
}

float ViewDepthAt(ivec2 q) {
    q = clamp(q, ivec2(0), ivec2(uTexSize) - 1);
    return LinearDepth(vec2(q) + 0.5, texelFetch(uSceneDepth, q, 0).r);
}

// The pixel shows the surface the history saw there, away from any edge in depth. Allows for the surface's own slope
// across a pixel, taken on whichever side is flatter so an edge doesn't count, as the jitter shifts it.
bool SameSurface(ivec2 p, float nearest, float prevDepth, float expected) {
    float c = ViewDepthAt(p);
    float slope = min(abs(c - ViewDepthAt(p - ivec2(1, 0))), abs(ViewDepthAt(p + ivec2(1, 0)) - c)) +
                  min(abs(c - ViewDepthAt(p - ivec2(0, 1))), abs(ViewDepthAt(p + ivec2(0, 1)) - c));
    float tolerance = SAME_SURFACE * expected + 1.5 * slope;
    bool nearEdge = c - LinearDepth(vec2(p) + 0.5, nearest) > tolerance;
    return !nearEdge && abs(prevDepth - expected) <= tolerance;
}

// How much was drawn over the opaque world here, after it was lit: water, flames, particles, glows
float DrawnOver(ivec2 p) {
    return Luma(texelFetch(uWorldImage, p, 0).rgb) - Luma(texelFetch(uOpaqueImage, p, 0).rgb);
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
    // The surface the pixel would show without the jitter, which is what the history holds. A still camera then
    // reads the history right at its texels, which keeps it from blurring as it is resampled frame after frame.
    vec3 world = Unproject(gl_FragCoord.xy + uJitterPixels, min(n.nearest, 0.5 + 0.4999 * DEPTH_SCALE));
    // Water lies over the ground the depth holds, so the pixel is followed back along the water's surface
    vec3 dir = normalize(world - uEye);
    int plane;
    float waterDistance = WaterDistance(dir, sky ? 1e30 : distance(world, uEye), plane);
    bool water = plane >= 0;
    if (water) {
        world = uEye + dir * waterDistance;
        sky = false;
    }
    float depth = sky ? 0.0 : Project(world).w;
    float drawnOver = DrawnOver(p);
    outDepth = vec4(depth, drawnOver, 0.0, 0.0);
    vec4 prev = uPrevViewProj * vec4(sky ? world - uEye : world, sky ? 0.0 : 1.0);
    vec2 pix = (prev.xy / max(prev.w, 1e-4) * 0.5 + 0.5) * uPrevViewport.zw + uPrevViewport.xy;
    bool onScreen = prev.w > 1e-4 && all(greaterThanEqual(pix, uPrevViewport.xy)) &&
                    all(lessThan(pix, uPrevViewport.xy + uPrevViewport.zw));
    if (uHistoryValid < 0.5 || OutsideViewport(gl_FragCoord.xy) || !onScreen) {
        fragColor = vec4(texelFetch(uSceneColor, p, 0).rgb, 0.0);
        return;
    }

    // Steadiness builds over frames of the same surface, so a pixel an actor has just crossed is held tightly until
    // what it saw before has left its history
    ivec2 q = ivec2(pix);
    // What is drawn over the surface lies outside the depth, so it is only steady while it stays as it was: a flame or
    // a ripple changes from frame to frame, a still glow doesn't. Without the opaque image to tell, nothing is steady.
    vec2 prevSurface = texelFetch(uHistoryDepth, q, 0).rg;
    bool overSteady = uOpaqueImageValid > 0.5 && abs(drawnOver - prevSurface.g) <= DRAWN_OVER_CHANGE;
    bool same = !sky && !water && overSteady && SameSurface(p, n.nearest, prevSurface.r, prev.w);
    float steady = same ? min(texelFetch(uHistory0, q, 0).a + 1.0 / STEADY_FRAMES, 1.0) : 0.0;
    // Only while the camera holds still: in motion the image is soft enough, and the history is resampled each frame and
    // soon blurs if held loosely
    float still = 1.0 - smoothstep(0.25, 1.0, length(pix - gl_FragCoord.xy));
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

const float EDGE_THRESHOLD = 0.125;   // Contrast that counts as an edge, relative to the brightest neighbor
const float EDGE_THRESHOLD_MIN = 0.0312; // ...and at least this much, so dark noise is left alone
const float SUBPIXEL = 0.75;          // How much edges thinner than a pixel are blended
const int SEARCH_STEPS = 10;
const float STEP_SIZES[SEARCH_STEPS] = float[](1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 4.0, 8.0);

ivec2 gLast;

float LumaAt(ivec2 p) {
    return Luma(texelFetch(uSceneColor, clamp(p, ivec2(0), gLast), 0).rgb);
}

float LumaAt(vec2 uv) {
    return Luma(textureLod(uSceneColor, uv, 0.0).rgb);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 color = texelFetch(uSceneColor, p, 0).rgb;
    fragColor = vec4(color, 1.0);
    if (OutsideViewport(gl_FragCoord.xy)) {
        return;
    }
    gLast = textureSize(uSceneColor, 0) - 1;
    vec2 texel = 1.0 / vec2(textureSize(uSceneColor, 0));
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
    fragColor = vec4(textureLod(uSceneColor, uv + offset, 0.0).rgb, 1.0);
}
)";

// Contrast-adaptive sharpening: each pixel is pushed away from its four neighbors, more where the neighborhood is flat
// and less where it already has contrast, so edges don't ring
static const char* kSharpenFs = R"(
uniform sampler2D uSceneColor;
uniform float uSharpness; // 0 to 1

out vec4 fragColor;

vec3 At(ivec2 p, ivec2 last) {
    return texelFetch(uSceneColor, clamp(p, ivec2(0), last), 0).rgb;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 c = texelFetch(uSceneColor, p, 0).rgb;
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(c, 1.0);
        return;
    }
    ivec2 last = textureSize(uSceneColor, 0) - 1;
    vec3 n = At(p + ivec2(0, 1), last), s = At(p + ivec2(0, -1), last);
    vec3 e = At(p + ivec2(1, 0), last), w = At(p + ivec2(-1, 0), last);
    vec3 ne = At(p + ivec2(1, 1), last), nw = At(p + ivec2(-1, 1), last);
    vec3 se = At(p + ivec2(1, -1), last), sw = At(p + ivec2(-1, -1), last);

    // Soft minimum and maximum: the cross's plus the whole neighborhood's, so a lone corner counts for less
    vec3 crossMin = min(c, min(min(n, s), min(e, w)));
    vec3 crossMax = max(c, max(max(n, s), max(e, w)));
    vec3 lo = crossMin + min(crossMin, min(min(ne, nw), min(se, sw)));
    vec3 hi = crossMax + max(crossMax, max(max(ne, nw), max(se, sw)));
    lo = clamp(lo, 0.0, 2.0);
    hi = clamp(hi, 0.0, 2.0);

    // How much room is left before the neighborhood clips at black or white, which is how hard it may be sharpened
    vec3 amount = sqrt(clamp(min(lo, 2.0 - hi) / max(hi, vec3(1e-4)), 0.0, 1.0));
    vec3 weight = amount * (-1.0 / mix(8.0, 5.0, uSharpness));
    vec3 result = (c + (n + s + e + w) * weight) / (1.0 + 4.0 * weight);
    fragColor = vec4(max(result, 0.0), 1.0);
}
)";

} // namespace Fast::PostFxShaders
