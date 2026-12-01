#pragma once

// GLSL for the post-fx sky: the cloud layer, which also shades the ground and the air under it, the stars, and the
// beams of searchlights

namespace Fast::PostFxShaders {

// A sheet of drifting cloud at one height. uCloudTex repeats over uCloudTileSize world units: r = the clouds' shapes,
// g = the cauliflower billows they're built of, each spread evenly over 0 to 1 so cover is close to the share of sky
// clouded.
static const char* kPreludeClouds = R"(
uniform sampler2D uCloudTex;
uniform float uCloudCover; // 0 when there are no clouds
uniform float uCloudBaseY;
uniform float uCloudTileSize;
uniform vec2 uCloudOffset;       // How far the shapes have drifted
uniform vec2 uCloudDetailOffset; // ...and the billows, which drift faster, so the clouds change as they go
uniform float uCloudShadowStrength;
uniform bool uCloudDome;      // Heaps of cloud standing over the land instead of a flat layer
uniform float uCloudTallness; // How tall the heaps rise, relative to the default

const float CLOUD_DETAIL_SCALE = 1.5; // Repeats of the billows per repeat of the shapes
const float CLOUD_BILLOWS = 0.3;      // Share of the billows in the clouds' outline
const float CLOUD_SOFT_EDGE = 0.22;   // How gradually a cloud thickens past its outline
const float CLOUD_SHADOW_LOD = 3.0;   // Mip level shadows read, which softens their edges

struct CloudUv {
    vec2 shape;
    vec2 billows;
};

CloudUv CloudUvAt(vec2 xz) {
    return CloudUv((xz + uCloudOffset) / uCloudTileSize,
                   (xz + uCloudDetailOffset) / uCloudTileSize * CLOUD_DETAIL_SCALE);
}

// 0 for clear air to 1 for the thickest cloud
float CloudDensityFrom(float shape, float billows) {
    float n = mix(shape, billows, CLOUD_BILLOWS);
    float edge = 1.0 - uCloudCover;
    float d = smoothstep(edge - 0.02, edge + CLOUD_SOFT_EDGE, n);
    // Toward full cover the gaps close into one sheet
    return mix(d, 1.0, smoothstep(0.85, 1.0, uCloudCover));
}

// From the shapes alone, for what only sees the clouds blurred: their shadows, and the light inside them. The billows
// stand in at their average.
float CloudShapeDensity(vec2 xz, float lod) {
    return CloudDensityFrom(textureLod(uCloudTex, CloudUvAt(xz).shape, lod).r, 0.5);
}

// The dome's clouds are heaps standing on a flat base at the cloud height, their ground plan the shapes of
// uCloudTex. A heap rises where the shapes are thick and narrows as it climbs, so near the horizon it's seen from the
// side and overhead from below. Heights are in rises, world units HeapRise() tall.
const float HEAP_TILES = 4.0;      // Flat-layer tiles a repeat of the heaps' shapes spans; whole, so drift never jumps
const float HEAP_RISE = 0.12;      // Of a repeat, at the default tallness
const float HEAP_TAPER = 0.6;      // How much thicker the shapes must be under a heap for it to rise one rise
const float HEAP_COVER_BIAS = 0.1; // Tapering leaves less sky clouded than the layer at the same cover
const float HEAP_BILLOWS = 0.6;    // How far the billows eat into a heap's outline, in rises
const float HEAP_BODY_LOD = 3.5;   // Mip of the blurred bodies that shade the heaps and the ground

// Heaps drifting near the eye thin away before they're overhead, so the sky shows them from the side, not from
// below; they shade nothing there either. The distance follows the cloud height, so the sky they leave clear is the
// same everywhere.
const float HEAP_CLEAR_NEAR = 1.2; // Cloud heights from the eye inside which no heap stands
const float HEAP_CLEAR_FAR = 2.0;  // ...and past which they stand in full

// How much a heap is eaten away near the eye, in how far its shapes pass the cover's edge
float HeapClearing(vec2 xz) {
    float height = max(uCloudBaseY - uEye.y, 1.0);
    float near = 1.0 - smoothstep(HEAP_CLEAR_NEAR * height, HEAP_CLEAR_FAR * height, length(xz - uEye.xz));
    return near * 1.5;
}

// Height in rises a heap stands over a point, from how far the shapes there pass the cover's edge. The square root
// rounds the tops into domes and steepens the sides, as on a cumulus, instead of the noise's peaks.
float HeapProfile(float pastEdge) {
    return sign(pastEdge) * sqrt(abs(pastEdge) / HEAP_TAPER);
}

float HeapTile() {
    return uCloudTileSize * HEAP_TILES;
}

float HeapRise() {
    return HeapTile() * HEAP_RISE * uCloudTallness;
}

vec2 HeapUv(vec2 xz) {
    return (xz + uCloudOffset) / HeapTile();
}

// How far into a heap's blurred body a point is, 0 outside to 1 deep in, for what only sees the heaps blurred
float HeapBody(vec3 pos) {
    float rise = (pos.y - uCloudBaseY) / HeapRise();
    if (rise < -0.01) {
        return 0.0;
    }
    float shape = textureLod(uCloudTex, HeapUv(pos.xz), HEAP_BODY_LOD).r;
    float height = HeapProfile(shape + HEAP_COVER_BIAS + 0.1 - (1.0 - uCloudCover) - HeapClearing(pos.xz));
    return smoothstep(-0.2, 0.4, height - max(rise, 0.0));
}

// Share of the sun the heaps keep from a point: the thickest heap its path to the sun crosses, looked for low, middle
// and high in them. A low sun's path climbs through them far off, past the clear sky near the eye.
float HeapShadow(vec3 pos) {
    float slope = max(uLightDir.y, 0.05);
    vec3 base = pos + uLightDir * ((uCloudBaseY - pos.y) / slope);
    vec3 up = uLightDir * (HeapRise() / slope);
    return max(HeapBody(base + up * 0.1), max(HeapBody(base + up * 0.45), HeapBody(base + up * 0.8)));
}

// Share of the sun or moon that the clouds let through to a point below them
float CloudShadow(vec3 pos) {
    float above = uCloudBaseY - pos.y;
    if (uCloudCover <= 0.0 || uCloudShadowStrength <= 0.0 || above <= 0.0) {
        return 1.0;
    }
    if (uCloudDome) {
        float strength = uCloudShadowStrength * (1.0 - smoothstep(0.75, 1.0, uCloudCover));
        return 1.0 - strength * HeapShadow(pos);
    }
    vec2 xz = pos.xz + uLightDir.xz / max(uLightDir.y, 0.1) * above;
    // A sky closing over spreads its light evenly instead, which the overcast grade stands in for
    float strength = uCloudShadowStrength * (1.0 - smoothstep(0.75, 1.0, uCloudCover));
    return 1.0 - strength * CloudShapeDensity(xz, CLOUD_SHADOW_LOD);
}
)";

// Searchlight beams: soft tubes of light in the air, widening from their source
static const char* kPreludeBeams = R"(
const int MAX_BEAMS = 2;
uniform int uBeamCount;
uniform vec3 uBeamOrigin[MAX_BEAMS];
uniform vec3 uBeamDir[MAX_BEAMS];
uniform vec3 uBeamColor[MAX_BEAMS]; // Times the strength setting
uniform vec3 uBeamShape[MAX_BEAMS]; // Length, radius at the source, radius at the far end

const float BEAM_AIR = 1.0 / 1200.0; // Share of the light the air scatters per world unit

// The light one beam scatters toward the eye along a view ray that ends sceneDist away. Across the beam its light
// falls off as a gaussian, so along a ray crossing it the light sums to that gaussian's integral at the ray's
// closest approach: exact for a straight tube and close for one widening this slowly.
vec3 BeamGlow(int i, vec3 dir, float sceneDist) {
    vec3 axis = uBeamDir[i];
    vec3 fromOrigin = uEye - uBeamOrigin[i];
    float len = uBeamShape[i].x;
    float b = dot(dir, axis);
    float sin2 = max(1.0 - b * b, 1e-4);
    float t = clamp((b * dot(axis, fromOrigin) - dot(dir, fromOrigin)) / sin2, 0.0, sceneDist);
    vec3 closest = uEye + dir * t;
    float s = clamp(dot(closest - uBeamOrigin[i], axis), 0.0, len);
    float along = s / len;
    float radius = mix(uBeamShape[i].y, uBeamShape[i].z, along);
    vec3 offAxis = closest - (uBeamOrigin[i] + axis * s);
    float core = exp(-dot(offAxis, offAxis) / (radius * radius));
    float path = min(radius * 1.7725 / sqrt(sin2), len);
    // It brightens just past its source and fades out over its far half
    float fade = smoothstep(0.0, 0.03, along) * (1.0 - smoothstep(0.5, 1.0, along));
    // Light leaving the source scatters mostly onward, so looking back down the beam is brightest
    float phase = Phase(0.45, -b);
    return uBeamColor[i] * (core * path * BEAM_AIR * fade * phase);
}

vec3 Beams(vec3 dir, float sceneDist) {
    vec3 glow = vec3(0.0);
    for (int i = 0; i < uBeamCount; i++) {
        glow += BeamGlow(i, dir, sceneDist);
    }
    return glow;
}
)";

// Opaque stage, sky pass: the cloud layer over the sky and anything beyond it, and the stars behind them, blended
// over the lit world premultiplied
static const char* kSkyFs = R"(
uniform sampler2D uSceneDepth;
uniform vec3 uCloudLitColor;
uniform vec3 uCloudShadeColor;
uniform vec3 uCloudFlash; // Lightning lighting the clouds from inside
uniform float uStarAmount; // Times the brightness setting; 0 by day
uniform float uStarDensity;
uniform float uStarTwinkle;
uniform mat3 uStarRotation; // World directions to the turning star sphere's
uniform float uSkyUp;       // 1, or -1 for a sky drawn upside down
const int MAX_SKY_STARS = 16;
uniform int uNumStars;
uniform vec3 uStarDir[MAX_SKY_STARS];
uniform vec3 uStarColor[MAX_SKY_STARS];

out vec4 fragColor;

const float CLOUD_FADE_TILES = 4.0;  // Distance, in tile sizes, over which far clouds fade into the haze
const float CLOUD_MAX_TILES = 12.0;  // ...and past which the layer is left out
const float CLOUD_OPACITY = 3.5;
const float CLOUD_THICKNESS = 0.035; // Of a tile, for the light that reaches into the clouds from the side

// Seen from below, the heaps are marched from their base to the most they can rise at this cover
const int HEAP_STEPS = 24;
const int HEAP_REFINE = 5;
const float HEAP_MAX_TILES = 4.0;    // Repeats of the shapes out to which heaps are drawn
const float HEAP_FADE_TILES = 2.0;   // ...over which far heaps fade into the haze
const float HEAP_MIN_LOD = 1.0;      // Least mip the shapes are read at
const float HEAP_DOME_LOD = 2.5;     // ...and the domes, which smooths them
const float HEAP_DETAIL_SCALE = 6.0; // Repeats of the billows per repeat of the shapes
const float HEAP_DEPTH_PROBE = 0.02; // Repeats of the shapes past where a ray enters a dome that tell how deep it goes
const float HEAP_SOFT_EDGE = 0.3;    // In rises
const float HEAP_SUN_REACH = 0.12;   // Repeats of the shapes toward the sun that shade a point of a heap
const float HEAP_SHADE = 0.9;        // How deep the painted shade goes
const float DOME_OVERCAST_FROM = 0.7;  // Cover past which an overcast sheet spreads behind the heaps
const float DOME_OVERCAST_HIDES = 0.7; // Share of the heaps a fully closed sky hides

const float STAR_CELLS = 220.0; // Across each face of the cube the star field is laid out on
const float STAR_CHANCE = 0.045;
const vec3 MILKY_WAY_POLE = vec3(0.32, 0.25, 0.91);

// Where a view ray meets the cloud layer, and how far along it
struct CloudHit {
    vec2 xz;
    float t;
    bool hit;
};

CloudHit HitClouds(vec3 dir, float sceneDist) {
    float above = uCloudBaseY - uEye.y;
    float dy = abs(dir.y) < 1e-4 ? 1e-4 : dir.y;
    float maxT = uCloudTileSize * CLOUD_MAX_TILES;
    float t = above / dy;
    bool hit = uCloudCover > 0.0 && t > 0.0 && t < min(sceneDist, maxT);
    t = clamp(t, 0.0, maxT);
    return CloudHit(uEye.xz + dir.xz * t, t, hit);
}

// Sampled with the gradients of the ray's own hit, so far clouds read blurrier mips instead of shimmering
float CloudDensityGrad(vec2 xz, vec2 dx, vec2 dy) {
    CloudUv uv = CloudUvAt(xz);
    float shape = textureGrad(uCloudTex, uv.shape, dx, dy).r;
    float billows = textureGrad(uCloudTex, uv.billows, dx * CLOUD_DETAIL_SCALE, dy * CLOUD_DETAIL_SCALE).g;
    return CloudDensityFrom(shape, billows);
}

// Share of the sun reaching a point of the layer through the cloud around it, toward the sun
float CloudSunlight(vec2 xz, float d) {
    if (uCloudBaseY < uEye.y) {
        // The tops, seen from above, face the sun
        return 1.0 - 0.3 * d;
    }
    vec2 toSun = uLightDir.xz / max(uLightDir.y, 0.2) * uCloudTileSize * CLOUD_THICKNESS;
    float occlusion = d;
    for (int i = 1; i <= 3; i++) {
        occlusion += CloudShapeDensity(xz + toSun * (float(i) / 3.0), 1.0);
    }
    return exp(-occlusion * 0.25 * 2.2 / max(uLightDir.y, 0.3));
}

// Lit like the game's own painted clouds, whose white the skybox tints to uCloudLitColor this time of day. Light
// bounces around inside a cloud many times, so even its far side from the sun keeps much of it.
vec3 CloudColor(vec3 dir, float d, float sunlight) {
    vec3 shade = mix(uCloudLitColor, uCloudShadeColor, 0.45) * mix(1.0, 0.8, d);
    // Thin edges glow toward the sun
    float silver = uHasSun > 0.5 ? pow(max(dot(dir, uLightDir), 0.0), 8.0) * (1.0 - d) * 1.5 : 0.0;
    vec3 color = mix(shade, uCloudLitColor * (1.0 + silver), 0.3 + 0.7 * sunlight);
    return color + uCloudFlash * (0.4 + 0.6 * d);
}

// The game's shade color, mostly kept to the lit color's hue, as the sky lights a cloud's shaded side
vec3 HeapShadeColor() {
    return mix(uCloudLitColor, uCloudShadeColor, 0.3) * 0.85;
}

// The most a heap can rise at this cover, where even the thickest shapes, tapered, fall short
float HeapMaxRise() {
    return HeapProfile(1.0 + HEAP_COVER_BIAS - (1.0 - uCloudCover) + 0.02);
}

// Mip of the shapes for a pixel's footprint this far away
float HeapLod(float t, float pixelAngle) {
    return max(log2(pixelAngle * t / HeapTile() * float(textureSize(uCloudTex, 0).x)), HEAP_MIN_LOD);
}

// Where a view ray meets a heap: the point, how far along the ray, how thick the heap is there, and its billows
struct HeapHit {
    vec3 pos;
    float t;
    float d;
    float billows;
};

// How far a point is inside the heaps' smooth domes, in rises, negative outside
float HeapInside(vec3 pos, float lod) {
    float shape = textureLod(uCloudTex, HeapUv(pos.xz), max(lod, HEAP_DOME_LOD)).r;
    float height = HeapProfile(shape + HEAP_COVER_BIAS - (1.0 - uCloudCover) - HeapClearing(pos.xz));
    return height - max((pos.y - uCloudBaseY) / HeapRise(), 0.0);
}

// The billows on a heap's surface, fixed in the world: read across the three planes and blended by which way the
// eye looks at them, so sides and tops both get them without stretching. Flat bottoms face straight down.
float HeapBillows(vec3 pos, vec3 dir, float lod) {
    vec3 p = (pos + vec3(uCloudDetailOffset.x, 0.0, uCloudDetailOffset.y)) / HeapTile() * HEAP_DETAIL_SCALE;
    float bottom = 1.0 - smoothstep(0.0, 0.05, (pos.y - uCloudBaseY) / HeapRise());
    vec3 w = dir * dir;
    w = mix(w / (w.x + w.y + w.z), vec3(0.0, 1.0, 0.0), bottom);
    // A bottom seen far off is squeezed into few pixels, so it reads a blurrier mip
    float billowLod = lod + log2(HEAP_DETAIL_SCALE) + bottom * log2(1.0 / max(dir.y, 0.05));
    return w.x * textureLod(uCloudTex, p.zy, billowLod).g + w.y * textureLod(uCloudTex, p.xz, billowLod).g +
           w.z * textureLod(uCloudTex, p.xy, billowLod).g;
}

// A heap where a view ray enters its dome: thick where the ray goes deep into it, thin near its outline, where the
// billows eat into it
HeapHit HeapAt(vec3 pos, vec3 dir, float t, float lod) {
    float depth = HeapInside(pos + dir * (HeapTile() * HEAP_DEPTH_PROBE), lod);
    float billows = HeapBillows(pos, dir, lod);
    float d = smoothstep(0.0, HEAP_SOFT_EDGE, depth + (billows - 0.5) * HEAP_BILLOWS);
    return HeapHit(pos, t, d, billows);
}

// The first heap a view ray meets: marched from the heaps' base to the most they can rise, then narrowed down to
// where it enters a dome. Where the billows leave nothing of the dome, it carries on to the heaps behind.
HeapHit MarchHeaps(vec3 dir, float pixelAngle) {
    HeapHit miss = HeapHit(vec3(0.0), 0.0, 0.0, 0.5);
    float maxT = HeapTile() * HEAP_MAX_TILES;
    float t0 = (uCloudBaseY - uEye.y) / dir.y;
    if (dir.y <= 0.0 || t0 <= 0.0 || t0 > maxT) {
        return miss;
    }
    float t1 = min((uCloudBaseY + HeapRise() * HeapMaxRise() - uEye.y) / dir.y, maxT);
    float stepT = (t1 - t0) / float(HEAP_STEPS);
    bool inside = false;
    for (int i = 0; i <= HEAP_STEPS; i++) {
        float t = t0 + stepT * float(i);
        float lod = HeapLod(t, pixelAngle);
        bool now = HeapInside(uEye + dir * t, lod) >= 0.0;
        // Only where the ray enters a dome
        if (!now || inside) {
            inside = now;
            continue;
        }
        inside = true;
        float lo = max(t - stepT, t0), hi = t;
        for (int k = 0; k < HEAP_REFINE && i > 0; k++) {
            float mid = 0.5 * (lo + hi);
            if (HeapInside(uEye + dir * mid, lod) < 0.0) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        HeapHit hit = HeapAt(uEye + dir * hi, dir, hi, lod);
        if (hit.d > 0.02) {
            return hit;
        }
    }
    return miss;
}

// How much of a heap is painted in shade: its middle, its lower part, and most of all the side away from the sun,
// in patches the billows edge
float HeapShade(HeapHit hit) {
    vec3 toSun = uLightDir * (HeapTile() * HEAP_SUN_REACH);
    float between = 0.5 * (HeapBody(hit.pos + toSun * 0.5) + HeapBody(hit.pos + toSun));
    float rise = (hit.pos.y - uCloudBaseY) / HeapRise();
    float paint = 0.4 * HeapBody(hit.pos) + 0.5 * between + 0.35 * (1.0 - clamp(rise, 0.0, 1.0)) +
                  (hit.billows - 0.5) * 0.25;
    return smoothstep(0.35, 0.85, paint);
}

// A heap where a view ray meets one, premultiplied, a = coverage
vec4 HeapClouds(vec3 dir, float pixelAngle) {
    HeapHit hit = MarchHeaps(dir, pixelAngle);
    if (hit.d <= 0.0) {
        return vec4(0.0);
    }
    float shade = HeapShade(hit) * (0.5 + 0.5 * hit.d) * HEAP_SHADE;
    // Light glows through toward the sun, least through the shaded parts
    float glow = uHasSun > 0.5 ? pow(max(dot(dir, uLightDir), 0.0), 4.0) * 0.6 * (1.0 - 0.6 * shade) : 0.0;
    vec3 color = mix(uCloudLitColor, HeapShadeColor(), shade) + uCloudLitColor * glow;
    color += uCloudFlash * (0.4 + 0.6 * hit.d);
    float alpha = (1.0 - exp(-hit.d * 4.0)) * exp(-hit.t / (HeapTile() * HEAP_FADE_TILES));
    return vec4(color * alpha, alpha);
}

// As the sky closes over, the flat layer's overcast sheet spreads behind the heaps, straight overhead too
vec4 DomeOvercast(vec3 dir, float sceneDist) {
    float amount = smoothstep(DOME_OVERCAST_FROM, 1.0, uCloudCover);
    CloudHit hit = HitClouds(dir, sceneDist);
    if (amount <= 0.0 || !hit.hit) {
        return vec4(0.0);
    }
    vec3 color = CloudColor(dir, 1.0, CloudSunlight(hit.xz, 1.0));
    float alpha = (1.0 - exp(-CLOUD_OPACITY)) * exp(-hit.t / (uCloudTileSize * CLOUD_FADE_TILES)) * amount;
    return vec4(color * alpha, alpha);
}

// The overcast, then the heaps over it. They show only against the sky, rising out of the haze over the horizon,
// and under a closed sky they sink into the overcast.
vec4 DomeClouds(vec3 dir, float sceneDist, float pixelAngle) {
    vec4 clouds = DomeOvercast(dir, sceneDist);
    float show = smoothstep(-0.01, 0.06, dir.y) * (1.0 - DOME_OVERCAST_HIDES * smoothstep(0.85, 1.0, uCloudCover));
    if (uCloudCover <= 0.0 || show <= 0.0) {
        return clouds;
    }
    vec4 heaps = HeapClouds(dir, pixelAngle) * show;
    return heaps + clouds * (1.0 - heaps.a);
}

// Premultiplied cloud color, a = coverage
vec4 CloudLayer(vec3 dir, CloudHit hit, vec2 dx, vec2 dy) {
    if (!hit.hit) {
        return vec4(0.0);
    }
    float d = CloudDensityGrad(hit.xz, dx, dy);
    if (d <= 0.0) {
        return vec4(0.0);
    }
    vec3 color = CloudColor(dir, d, CloudSunlight(hit.xz, d));
    // Far clouds fade into the game's own sky at the horizon
    float alpha = (1.0 - exp(-d * CLOUD_OPACITY)) * exp(-hit.t / (uCloudTileSize * CLOUD_FADE_TILES));
    return vec4(color * alpha, alpha);
}

// The cell of the cube-mapped star field a direction falls in, and the face's axis
struct StarCell {
    vec2 cell;
    float face;
};

StarCell StarCellAt(vec3 s) {
    vec3 a = abs(s);
    vec2 uv;
    float face;
    if (a.x >= a.y && a.x >= a.z) {
        face = s.x > 0.0 ? 0.0 : 1.0;
        uv = s.yz / a.x;
    } else if (a.y >= a.z) {
        face = s.y > 0.0 ? 2.0 : 3.0;
        uv = s.xz / a.y;
    } else {
        face = s.z > 0.0 ? 4.0 : 5.0;
        uv = s.xy / a.z;
    }
    return StarCell(floor((uv * 0.5 + 0.5) * STAR_CELLS), face);
}

// Back from a point on a face of the cube to a direction
vec3 FaceDirection(vec2 uv, float face) {
    float side = mod(face, 2.0) < 0.5 ? 1.0 : -1.0;
    if (face < 1.5) {
        return normalize(vec3(side, uv));
    } else if (face < 3.5) {
        return normalize(vec3(uv.x, side, uv.y));
    }
    return normalize(vec3(uv, side));
}

// Scintillation: the air near the horizon makes stars flicker more
float Twinkle(float seed, float elevation) {
    float amount = mix(0.75, 0.3, clamp(elevation, 0.0, 1.0)) * uStarTwinkle;
    float n = ValueNoise(vec2(uTime * 5.0, seed * 173.0)) * 2.0 - 1.0;
    return max(1.0 + amount * n, 0.0);
}

// A star as a pixel-sized blur, so it stays steady at any resolution instead of popping between pixels
float StarSpot(vec3 s, vec3 starDir, float pixelAngle) {
    vec3 off = s - starDir;
    return exp(-dot(off, off) / (2.0 * pixelAngle * pixelAngle));
}

vec3 StarColor(float t) {
    return mix(mix(vec3(0.7, 0.8, 1.0), vec3(1.0, 0.97, 0.9), smoothstep(0.0, 0.6, t)), vec3(1.0, 0.75, 0.55),
               smoothstep(0.75, 1.0, t));
}

vec3 FieldStars(vec3 s, float pixelAngle, float elevation, float band) {
    StarCell c = StarCellAt(s);
    vec2 key = c.cell + c.face * 577.0;
    if (Hash12(key * 1.37 + 0.5) > STAR_CHANCE * uStarDensity * (1.0 + 3.0 * band)) {
        return vec3(0.0);
    }
    vec2 inCell = 0.2 + 0.6 * vec2(Hash12(key + 11.1), Hash12(key + 29.7));
    vec3 starDir = FaceDirection((c.cell + inCell) / STAR_CELLS * 2.0 - 1.0, c.face);
    float brightness = 0.09 + 1.4 * pow(Hash12(key + 53.3), 12.0) + 0.3 * pow(Hash12(key + 71.9), 3.0);
    float seed = Hash12(key + 97.1);
    return StarColor(Hash12(key + 13.7)) * brightness * Twinkle(seed, elevation) * StarSpot(s, starDir, pixelAngle);
}

vec3 FixedStars(vec3 s, float pixelAngle, float elevation) {
    vec3 light = vec3(0.0);
    for (int i = 0; i < uNumStars; i++) {
        float spot = StarSpot(s, uStarDir[i], pixelAngle * 1.3);
        if (spot > 1e-3) {
            light += uStarColor[i] * 1.6 * spot * Twinkle(float(i) * 0.37, elevation);
        }
    }
    return light;
}

// The faint glow of the galaxy's band, patchy along its length
vec3 MilkyWay(vec3 s, float band) {
    float patches = ValueNoise(s.xy * 9.0 + s.z * 4.0) * 0.6 + ValueNoise(s.yz * 23.0) * 0.4;
    return vec3(0.55, 0.6, 0.8) * band * patches * 0.035;
}

vec3 Stars(vec3 dir, float pixelAngle) {
    float elevation = dir.y * uSkyUp;
    if (uStarAmount <= 0.0 || elevation < -0.02) {
        return vec3(0.0);
    }
    vec3 s = uStarRotation * dir;
    float band = exp(-pow(dot(s, MILKY_WAY_POLE) / 0.16, 2.0));
    vec3 light = FieldStars(s, pixelAngle, elevation, band) + FixedStars(s, pixelAngle, elevation) + MilkyWay(s, band);
    // The air near the horizon dims them
    return light * uStarAmount * smoothstep(-0.02, 0.25, elevation);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(uSceneDepth, p, 0).r;
    ViewRay ray = RayThrough(gl_FragCoord.xy, depth);
    // Gradients are taken for every pixel, before anything branches, so they stay defined
    CloudHit hit = HitClouds(ray.dir, ray.dist);
    vec2 uv = CloudUvAt(hit.xz).shape;
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    float pixelAngle = max(length(dFdx(ray.dir)), length(dFdy(ray.dir)));
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(0.0);
        return;
    }
    bool sky = IsSky(depth);
    vec4 clouds = vec4(0.0);
    if (!uCloudDome) {
        clouds = CloudLayer(ray.dir, hit, dx, dy);
    } else if (sky) {
        clouds = DomeClouds(ray.dir, ray.dist, pixelAngle);
    }
    vec3 stars = sky ? Stars(ray.dir, pixelAngle) * (1.0 - clouds.a) : vec3(0.0);
    fragColor = vec4(clouds.rgb + stars, clouds.a);
}
)";

} // namespace Fast::PostFxShaders
