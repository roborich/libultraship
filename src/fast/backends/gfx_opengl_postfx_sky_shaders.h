#pragma once

// GLSL for the post-fx sky: the cloud layer, which also shades the ground and the air under it, the stars, the sea of
// cloud below high scenes, and the beams of searchlights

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

const float CLOUD_DETAIL_SCALE = 1.5; // Repeats of the billows per repeat of the shapes
const float CLOUD_BILLOWS = 0.3;      // Share of the billows in the clouds' outline
const float CLOUD_SOFT_EDGE = 0.22;   // How gradually a cloud thickens past its outline
const float CLOUD_SHADOW_LOD = 3.0;   // Mip level shadows read, which softens their edges
const float CLOUD_EDGE_LEAD = 0.02;   // How far short of the edge cover sets a cloud starts to show

struct CloudUv {
    vec2 shape;
    vec2 billows;
};

CloudUv CloudUvAt(vec2 xz) {
    return CloudUv((xz + uCloudOffset) / uCloudTileSize,
                   (xz + uCloudDetailOffset) / uCloudTileSize * CLOUD_DETAIL_SCALE);
}

// 0 for clear air to 1 for the thickest cloud, from the shapes and billows mixed, as cover cuts them out
float CloudEdgeDensity(float n, float softEdge) {
    float edge = 1.0 - uCloudCover;
    return smoothstep(edge - CLOUD_EDGE_LEAD, edge + softEdge, n);
}

// How far toward full cover the layer's gaps have closed into one sheet
float CloudClosing() {
    return smoothstep(0.85, 1.0, uCloudCover);
}

float CloudDensityFrom(float shape, float billows) {
    return mix(CloudEdgeDensity(mix(shape, billows, CLOUD_BILLOWS), CLOUD_SOFT_EDGE), 1.0, CloudClosing());
}

// From the shapes alone, for what only sees the clouds blurred: their shadows, and the light inside them. The billows
// stand in at their average.
float CloudShapeDensity(vec2 xz, float lod) {
    return CloudDensityFrom(textureLod(uCloudTex, CloudUvAt(xz).shape, lod).r, 0.5);
}

// Share of the sun or moon that the clouds let through to a point below them
float CloudShadow(vec3 pos) {
    float above = uCloudBaseY - pos.y;
    if (uCloudCover <= 0.0 || uCloudShadowStrength <= 0.0 || above <= 0.0) {
        return 1.0;
    }
    vec2 xz = pos.xz + uLightDir.xz / max(uLightDir.y, 0.1) * above;
    // A sky closing over spreads its light evenly instead, which the overcast grade stands in for
    float strength = uCloudShadowStrength * (1.0 - smoothstep(0.75, 1.0, uCloudCover));
    return 1.0 - strength * CloudShapeDensity(xz, CLOUD_SHADOW_LOD);
}
)";

// How the sky lights the clouds drawn as upright heaps
static const char* kPreludeCloudLight = R"(
uniform vec3 uCloudLitColor;
uniform vec3 uCloudShadeColor;
uniform vec3 uCloudFlash; // Lightning lighting the clouds from inside

// How straight a direction looks at the sun, sharpened by a power, for light glowing through clouds toward it; 0 when
// there's no sun
float TowardSun(vec3 dir, float power) {
    return uHasSun > 0.5 ? pow(max(dot(dir, uLightDir), 0.0), power) : 0.0;
}

// Lightning lighting a cloud from inside, most where it's thickest
vec3 LightningGlow(float d) {
    return uCloudFlash * (0.4 + 0.6 * d);
}

// Which way the sun lies across the sky from a direction, in azimuth and elevation. Taken along the sky itself, so it
// turns smoothly through the point opposite the sun.
vec2 ToSunAngles(vec3 dir) {
    float horizontal = length(dir.xz);
    vec2 level = dir.xz / max(horizontal, 1e-4);
    vec3 alongAzimuth = vec3(level.y, 0.0, -level.x);
    vec3 up = vec3(-dir.y * level.x, horizontal, -dir.y * level.y);
    return vec2(dot(uLightDir, alongAzimuth) / max(horizontal, 1e-3), dot(uLightDir, up));
}

// The game's shade color, mostly kept to the lit color's hue, as the sky lights a cloud's shaded side
vec3 DomeShadeColor() {
    return mix(uCloudLitColor, uCloudShadeColor, 0.3) * 0.85;
}

// A heap's color for how much of it is in shade, with light glowing through toward the sun, least through the shade
vec3 RingColor(float shade, float d, float sunGlow) {
    float glow = sunGlow * 0.6 * (1.0 - 0.6 * shade);
    return mix(uCloudLitColor, DomeShadeColor(), shade) + uCloudLitColor * glow + LightningGlow(d);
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
uniform float uStarAmount; // Times the brightness setting; 0 by day
uniform float uStarDensity;
uniform float uStarTwinkle;
uniform mat3 uStarRotation; // World directions to the turning star sphere's
uniform float uSkyUp;       // 1, or -1 for a sky drawn upside down
uniform bool uCloudDome;      // Rings of upright clouds around the horizon instead of a flat layer
uniform float uCloudTallness; // How tall the rings' clouds heap, relative to the default
const int MAX_SKY_STARS = 16;
uniform int uNumStars;
uniform vec3 uStarDir[MAX_SKY_STARS];
uniform vec3 uStarColor[MAX_SKY_STARS];

out vec4 fragColor;

const float CLOUD_FADE_TILES = 4.0;  // Distance, in tile sizes, over which far clouds fade into the haze
const float CLOUD_MAX_TILES = 12.0;  // ...and past which the layer is left out
const float CLOUD_OPACITY = 3.5;
const float CLOUD_THICKNESS = 0.035; // Of a tile, for the light that reaches into the clouds from the side

// The dome's clouds stand in rings around the eye, each a band of heaps sitting on one base line, as a field of clouds
// at one distance would. Nearer rings sit higher, with bigger clouds, and are drawn over the farther ones, so clouds
// overlap instead of merging. Per ring, far to near (DOME_RINGS comes from the renderer): repeats of the shapes
// around the sky (even, so the shapes and the base line's wander, at half their rate, both meet behind the eye),
// radians a heap can rise above its base, and how far the haze takes it.
const float DOME_RING_REPEATS[DOME_RINGS] = float[](6.0, 4.0, 2.0);
const float DOME_RING_RISE[DOME_RINGS] = float[](0.175, 0.314, 0.524);
const float DOME_RING_HAZE[DOME_RINGS] = float[](1.0, 0.5, 0.0);
const vec2 DOME_RING_SEED[DOME_RINGS] = vec2[](vec2(0.37, 0.11), vec2(0.71, 0.53), vec2(0.13, 0.89));
// Per ring, from its pretend distance: the elevation of its base line, and how far its shapes (x) and its billows (y)
// have turned around the sky
uniform float uCloudRingElevation[DOME_RINGS];
uniform vec2 uCloudRingTurn[DOME_RINGS];
const float DOME_HEAP_ASPECT = 0.6;  // Heaps are this many times as tall as wide at the default tallness
const float DOME_ASPECT_AT = 0.3;    // ...measured this share of the way up their rise
const float DOME_WANDER = 0.044;     // Radians a ring's base line drifts up and down around the sky
const float DOME_WANDER_LOD = 4.0;   // Mip the wander is read at, which keeps it gentle
const float DOME_TAPER = 0.6;        // How quickly heaps narrow as they rise
const float DOME_COVER_BIAS = 0.1;   // Tapering leaves less sky clouded than the layer at the same cover
const float DOME_SOFT_EDGE = 0.12;
const float DOME_OPACITY = 4.0;
const float DOME_SHAPE_LOD = 1.5;    // Least mip the shapes are read at, which rounds their outlines
const float DOME_DETAIL_SCALE = 3.0; // Repeats of the billows per repeat of the shapes
const float DOME_FINE_SCALE = 3.0;   // ...and of the small puffs on them per repeat of the billows
const float DOME_FINE = 0.4;         // Share of the small puffs in the billows
const float DOME_BILLOWS = 0.35;     // How far the billows push a heap's outline in and out
const float DOME_BODY_LOD = 3.5;     // Mip of the blurred bodies that shade the heaps
const float DOME_SUN_REACH = 0.12;   // Repeats of the shapes toward the sun that shade a point of a heap
const float DOME_SHADE = 0.9;        // How deep the painted shade goes
const float DOME_HAZE = 0.35;        // Share of a ring's opacity the haze takes at its farthest
const float DOME_OVERCAST_FROM = 0.7;  // Cover past which an overcast sheet spreads behind the heaps
const float DOME_OVERCAST_HIDES = 0.7; // Share of the heaps a fully closed sky hides
// A heap's flat bottom fades in over the first share of its rise below the base line, and the billows move it up or
// down by half the second, so below the cut no heap shows
const float DOME_BOTTOM_SOFT = 0.06;
const float DOME_BOTTOM_ROUGH = 0.05;
const float DOME_BOTTOM_CUT = -(DOME_BOTTOM_SOFT + 0.5 * DOME_BOTTOM_ROUGH);

const float STAR_CELLS = 220.0; // Across each face of the cube the star field is laid out on
const float STAR_CHANCE = 0.045;
const vec3 MILKY_WAY_POLE = vec3(0.32, 0.25, 0.91);

// Where a view ray meets the cloud layer, and how far along it
struct CloudHit {
    vec2 xz;
    float t;
    bool hit;
};

CloudHit HitLayer(vec3 dir, float sceneDist) {
    float above = uCloudBaseY - uEye.y;
    float dy = abs(dir.y) < 1e-4 ? 1e-4 : dir.y;
    float maxT = uCloudTileSize * CLOUD_MAX_TILES;
    float t = above / dy;
    bool hit = uCloudCover > 0.0 && t > 0.0 && t < min(sceneDist, maxT);
    t = clamp(t, 0.0, maxT);
    return CloudHit(uEye.xz + dir.xz * t, t, hit);
}

// The share of the dome's heaps showing in a direction: they rise out of the haze over the horizon and thin out
// before straight up
float DomeFade(float up) {
    return smoothstep(-0.01, 0.06, up) * (1.0 - smoothstep(0.8, 0.97, up));
}

// Screen gradients of a direction's azimuth and elevation, worked out from the direction's own so the azimuth's wrap
// behind the eye leaves no seam
vec2 AngleGrad(vec3 dir, vec3 g) {
    float across2 = max(dot(dir.xz, dir.xz), 1e-6);
    return vec2((dir.z * g.x - dir.x * g.z) / across2, g.y / sqrt(across2));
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
    float silver = TowardSun(dir, 8.0) * (1.0 - d) * 1.5;
    vec3 color = mix(shade, uCloudLitColor * (1.0 + silver), 0.3 + 0.7 * sunlight);
    return color + LightningGlow(d);
}

// The layer where a view ray meets it, at this density, premultiplied, a = coverage. Far clouds fade into the game's
// own sky at the horizon.
vec4 LayerColor(vec3 dir, CloudHit hit, float d) {
    vec3 color = CloudColor(dir, d, CloudSunlight(hit.xz, d));
    float alpha = (1.0 - exp(-d * CLOUD_OPACITY)) * exp(-hit.t / (uCloudTileSize * CLOUD_FADE_TILES));
    return vec4(color * alpha, alpha);
}

// Where a view direction falls on one ring: texture coordinates, how far up its heaps (0 at their base, 1 at the most
// they rise), and the scales from radians of azimuth and elevation to texture units
struct RingPoint {
    vec2 uv;
    float rise;
    vec2 scale;
    float riseRange;
};

// How far up its heaps a ring can show any cloud at this cover: where even the thickest shapes, tapered, fall short
float RingTop() {
    float thickest = 1.0 + DOME_COVER_BIAS + 0.5 * DOME_BILLOWS;
    return (thickest - (1.0 - uCloudCover) + CLOUD_EDGE_LEAD) / DOME_TAPER;
}

float RingRiseRange(int i) {
    return DOME_RING_RISE[i] * uCloudTallness;
}

// Whether an elevation lies too far below or above a ring for any of its heaps to show, wherever its base line wanders
bool OffRing(int i, float elevation) {
    float riseRange = RingRiseRange(i);
    float rise = (elevation - uCloudRingElevation[i]) / riseRange;
    float wander = 0.5 * DOME_WANDER / riseRange;
    return rise + wander < DOME_BOTTOM_CUT || rise - wander > RingTop();
}

RingPoint OnRing(int i, vec2 angles) {
    float elevation = uCloudRingElevation[i];
    float riseRange = RingRiseRange(i);
    float across = DOME_RING_REPEATS[i] / (2.0 * PI);
    // A turn around the sky is shorter higher up, so heaps are given their shape at the height they're most seen
    float up = across / cos(elevation + riseRange * DOME_ASPECT_AT) / (DOME_HEAP_ASPECT * uCloudTallness);
    vec2 seed = DOME_RING_SEED[i];
    float u = (angles.x + uCloudRingTurn[i].x) * across + seed.x;
    float wander = textureLod(uCloudTex, vec2(u * 0.5, seed.y + 0.5), DOME_WANDER_LOD).r - 0.5;
    float base = elevation + wander * DOME_WANDER;
    return RingPoint(vec2(u, seed.y + (angles.y - base) * up), (angles.y - base) / riseRange, vec2(across, up),
                     riseRange);
}

// What cuts a heap off flat at its ring's base line, roughened only slightly by the billows
float FlatBottom(float rise, float billows) {
    return 2.0 * (1.0 - smoothstep(-DOME_BOTTOM_SOFT, 0.0, rise + (billows - 0.5) * DOME_BOTTOM_ROUGH));
}

// How thick a ring's heaps are at a point, 0 for clear sky, and the billows there, which also edge their shade
float RingDensity(int i, RingPoint p, vec2 dx, vec2 dy, out float billows) {
    billows = 0.5;
    vec2 gx = dx * p.scale, gy = dy * p.scale;
    float lod = log2(max(length(gx), length(gy)) * float(textureSize(uCloudTex, 0).x));
    float shape = textureLod(uCloudTex, p.uv, max(lod, DOME_SHAPE_LOD)).r;
    float taper = max(p.rise, 0.0) * DOME_TAPER;
    // The billows can push the outline out only so far, so shapes that fall short even then leave clear sky
    if (shape + DOME_COVER_BIAS + 0.5 * DOME_BILLOWS - taper < 1.0 - uCloudCover - CLOUD_EDGE_LEAD) {
        return 0.0;
    }
    // The billows turn a little faster than the shapes, so the heaps change as they go
    float billowsAhead = (uCloudRingTurn[i].y - uCloudRingTurn[i].x) * p.scale.x;
    vec2 billowUv = vec2(p.uv.x + billowsAhead, p.uv.y) * DOME_DETAIL_SCALE;
    vec2 billowGx = gx * DOME_DETAIL_SCALE, billowGy = gy * DOME_DETAIL_SCALE;
    billows = textureGrad(uCloudTex, billowUv, billowGx, billowGy).g;
    // Small puffs on the big ones, for the cauliflower outline
    float puffs = textureGrad(uCloudTex, billowUv * DOME_FINE_SCALE + 0.5, billowGx * DOME_FINE_SCALE,
                              billowGy * DOME_FINE_SCALE).g;
    billows = mix(billows, puffs, DOME_FINE);
    float n = shape + DOME_COVER_BIAS + (billows - 0.5) * DOME_BILLOWS - taper - FlatBottom(p.rise, billows);
    // The heaps keep their shapes at any cover, swelling and merging; the overcast behind them closes the sky
    return CloudEdgeDensity(n, DOME_SOFT_EDGE);
}

// A ring's blurred bodies, tapering as they rise, for what shades the heaps
float RingBody(vec2 uv, float rise) {
    float edge = 1.0 - uCloudCover;
    float n = textureLod(uCloudTex, uv, DOME_BODY_LOD).r - max(rise, 0.0) * DOME_TAPER;
    return smoothstep(edge - 0.15, edge + 0.25, n);
}

// How much of a heap is painted in shade: its middle, its lower part, and most of all the side away from the sun,
// in patches the billows edge
float RingShade(RingPoint p, vec2 toSunAngles, float billows) {
    vec2 toSun = toSunAngles * p.scale;
    toSun *= DOME_SUN_REACH / max(length(toSun), 1e-4);
    float riseToSun = toSun.y / p.scale.y / p.riseRange;
    float between = 0.5 * (RingBody(p.uv + toSun * 0.5, p.rise + riseToSun * 0.5) +
                           RingBody(p.uv + toSun, p.rise + riseToSun));
    float paint = 0.4 * RingBody(p.uv, p.rise) + 0.5 * between + 0.35 * (1.0 - clamp(p.rise, 0.0, 1.0)) +
                  (billows - 0.5) * 0.25;
    return smoothstep(0.35, 0.85, paint);
}

// One ring's heaps where a view direction falls, premultiplied, a = coverage
vec4 RingClouds(int i, vec2 angles, vec2 toSun, float sunGlow, vec2 dx, vec2 dy) {
    if (OffRing(i, angles.y)) {
        return vec4(0.0);
    }
    RingPoint p = OnRing(i, angles);
    if (p.rise < DOME_BOTTOM_CUT || p.rise > RingTop()) {
        return vec4(0.0);
    }
    float billows;
    float d = RingDensity(i, p, dx, dy, billows);
    if (d <= 0.0) {
        return vec4(0.0);
    }
    float shade = RingShade(p, toSun, billows) * (0.5 + 0.5 * d) * DOME_SHADE;
    float alpha = (1.0 - exp(-d * DOME_OPACITY)) * (1.0 - DOME_RING_HAZE[i] * DOME_HAZE);
    return vec4(RingColor(shade, d, sunGlow) * alpha, alpha);
}

// How far the overcast sheet has spread behind the heaps
float DomeOvercastAmount() {
    return smoothstep(DOME_OVERCAST_FROM, 1.0, uCloudCover);
}

// As the sky closes over, the flat layer's overcast sheet spreads behind the heaps, straight overhead too
vec4 DomeOvercast(vec3 dir, CloudHit layer) {
    float amount = DomeOvercastAmount();
    if (amount <= 0.0 || !layer.hit) {
        return vec4(0.0);
    }
    return LayerColor(dir, layer, 1.0) * amount;
}

// Over the sky only: the overcast, then the rings drawn far to near, each over the ones behind it
vec4 DomeClouds(vec3 dir, bool sky, CloudHit layer, vec2 dx, vec2 dy) {
    if (uCloudCover <= 0.0 || !sky) {
        return vec4(0.0);
    }
    vec4 clouds = DomeOvercast(dir, layer);
    float fade = DomeFade(dir.y);
    if (fade <= 0.0) {
        return clouds;
    }
    vec2 angles = vec2(atan(dir.x, dir.z), asin(clamp(dir.y, -1.0, 1.0)));
    vec2 toSun = ToSunAngles(dir);
    float sunGlow = TowardSun(dir, 4.0);
    // Under a closed sky the heaps sink into the overcast, as the flat layer's gaps close
    float show = fade * (1.0 - DOME_OVERCAST_HIDES * CloudClosing());
    for (int i = 0; i < DOME_RINGS; i++) {
        vec4 ring = RingClouds(i, angles, toSun, sunGlow, dx, dy) * show;
        clouds = ring + clouds * (1.0 - ring.a);
    }
    return clouds;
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
    return LayerColor(dir, hit, d);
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

// How far the clouds have closed over the sky. A closed sky hides the stars even where the haze thins the clouds
// toward the horizon and the dome's heaps sink into the overcast.
float SkyClosed() {
    return uCloudDome ? DomeOvercastAmount() : CloudClosing();
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(uSceneDepth, p, 0).r;
    ViewRay ray = RayThrough(gl_FragCoord.xy, depth);
    bool sky = IsSky(depth);
    // Gradients are taken for every pixel, before any per-pixel branch, so they stay defined
    CloudHit hit = HitLayer(ray.dir, ray.dist);
    vec2 dx, dy;
    if (uCloudDome) {
        dx = AngleGrad(ray.dir, dFdx(ray.dir));
        dy = AngleGrad(ray.dir, dFdy(ray.dir));
    } else {
        vec2 uv = CloudUvAt(hit.xz).shape;
        dx = dFdx(uv);
        dy = dFdy(uv);
    }
    float pixelAngle = max(length(dFdx(ray.dir)), length(dFdy(ray.dir)));
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(0.0);
        return;
    }
    vec4 clouds = uCloudDome ? DomeClouds(ray.dir, sky, hit, dx, dy) : CloudLayer(ray.dir, hit, dx, dy);
    vec3 stars = sky ? Stars(ray.dir, pixelAngle) * (1.0 - max(clouds.a, SkyClosed())) : vec3(0.0);
    fragColor = vec4(clouds.rgb + stars, clouds.a);
}
)";

// Opaque stage, after the sky: a sea of cloud below a scene that stands above the clouds. Banks of heaps like the Sky
// Dome's stand on cylinders around the scene's middle, and dissolve below their crests into a floor of cloud. They have
// real places in the world, so they shift as the eye moves, hide what lies beyond them, and what stands in them sinks
// into them. Blended over the lit world premultiplied.
static const char* kCloudSeaFs = R"(
uniform sampler2D uSceneDepth;
uniform sampler2D uCloudTex;
uniform vec2 uSeaCenter;
uniform float uSeaFloorY;
uniform float uSeaTallness;
uniform float uSeaTileSize;
uniform vec2 uCloudOffset;
uniform vec2 uCloudDetailOffset;
// Per bank, far to near (SEA_BANKS comes from the renderer): distance from the middle, the height its heaps rise from,
// and how far its shapes (x) and billows (y) have turned around it
uniform float uSeaRadius[SEA_BANKS];
uniform float uSeaCrestY[SEA_BANKS];
uniform vec2 uSeaTurn[SEA_BANKS];

out vec4 fragColor;

// Repeats of the shapes around each bank
const float SEA_REPEATS[SEA_BANKS] = float[](10.0, 8.0, 8.0, 6.0);
const vec2 SEA_SEED[SEA_BANKS] = vec2[](vec2(0.37, 0.11), vec2(0.71, 0.53), vec2(0.13, 0.89), vec2(0.52, 0.31));
const float SEA_RISE = 0.25;     // Share of a bank's distance its heaps rise at most, at the default tallness
const float SEA_ASPECT = 1.0;    // Height of the billows for their width at the default tallness
const float SEA_STRETCH = 0.35;  // The shapes are stretched up, so heaps stand whole instead of breaking into scraps
const float SEA_COVER = 0.6;     // Share of a bank's crest line that heaps rise from
const float SEA_SOFT_EDGE = 0.18;
const float SEA_TAPER = 0.6;     // How quickly heaps narrow as they rise
const float SEA_SOLID = 0.9;     // ...and close into solid cloud below the crest line
const float SEA_BILLOWS = 0.28;  // How far the billows push the outline in and out
const float SEA_SHAPE_LOD = 1.5; // Least mip the shapes are read at, which rounds their outlines
const float SEA_BODY_LOD = 2.5;  // Mip of the blurred bodies that shade the heaps
const float SEA_DETAIL_SCALE = 3.0; // Repeats of the billows per repeat of the shapes
const float SEA_FINE_SCALE = 3.0;   // ...and of the small puffs on them per repeat of the billows
const float SEA_FINE = 0.4;         // Share of the small puffs in the billows
const float SEA_SHADE = 0.9;        // How deep the painted shade goes
const float SEA_DEPTH = 1.2;        // How soon it sets in below a heap's top
const float SEA_PATCHES = 0.4;      // How far the billows push its edge in and out
const float SEA_RELIEF = 0.8;       // How much of it goes to the side turned from the sun
const float SEA_SUN_REACH = 0.05;   // Repeats of the shapes toward the sun that tell which side that is
const float SEA_HAZE = 0.3;         // Share of the farthest bank's shade the haze takes
const float SEA_SINK = 500.0;       // World units over which what stands in a bank fades into it
const float SEA_FLOOR_DETAIL = 3.0; // Whole, as the billows' drift wraps after a few repeats of the shapes
const float SEA_FLOOR_FROM = 20000.0; // Distances over which the floor fades into the horizon
const float SEA_FLOOR_TO = 70000.0;

// How thick the cloud is and how much of it is painted in shade
struct SeaCloud {
    float d;
    float shade;
};

float TexelLod(float texelsPerPixel) {
    return log2(max(texelsPerPixel, 1e-4) * float(textureSize(uCloudTex, 0).x));
}

vec4 Over(vec4 front, vec4 behind) {
    return front + behind * (1.0 - front.a);
}

vec4 SeaColor(SeaCloud c, float alpha, float sunGlow) {
    return vec4(RingColor(c.shade, c.d, sunGlow) * alpha, alpha);
}

// How deep in shade: what lies deeper in the bank, more on the side turned from the sun, in patches the billows edge
float SeaShade(float billows, float risesToSun, float deep) {
    float paint = 0.8 * deep + risesToSun * SEA_RELIEF + (0.5 - billows) * SEA_PATCHES;
    return smoothstep(0.3, 0.8, paint);
}

// Share of the cloud at t along the ray that shows before what the game drew there
float SeaShows(float sceneDist, float t) {
    return smoothstep(0.0, SEA_SINK, sceneDist - t);
}

// Where the ray leaves the cylinder a bank stands on, negative when it never meets it
float HitBank(vec3 dir, float radius) {
    vec2 from = uEye.xz - uSeaCenter;
    float a = max(dot(dir.xz, dir.xz), 1e-6);
    float b = dot(from, dir.xz);
    float inside = b * b - a * (dot(from, from) - radius * radius);
    return inside < 0.0 ? -1.0 : (sqrt(inside) - b) / a;
}

// The puffs a heap is built of at a point of its billows, small ones on big
float Puffs(vec2 uv, float lod) {
    float big = textureLod(uCloudTex, uv, lod).g;
    float small = textureLod(uCloudTex, uv * SEA_FINE_SCALE + 0.5, lod + log2(SEA_FINE_SCALE)).g;
    return mix(big, small, SEA_FINE);
}

// rise: how far up the heaps, 0 at the crest line and 1 at the most they rise
SeaCloud BankCloud(int i, vec2 uv, float rise, float lod, vec2 toSun) {
    // Stretched upward, so heaps stand as whole columns instead of breaking into loose scraps
    vec2 shapeUv = vec2(uv.x, SEA_SEED[i].y + (uv.y - SEA_SEED[i].y) * SEA_STRETCH);
    float shape = textureLod(uCloudTex, shapeUv, max(lod, SEA_SHAPE_LOD)).r;
    // The billows turn a little faster than the shapes, so the heaps change as they go
    float ahead = (uSeaTurn[i].y - uSeaTurn[i].x) * SEA_REPEATS[i] / (2.0 * PI);
    vec2 billowUv = vec2(uv.x + ahead, uv.y) * SEA_DETAIL_SCALE;
    float billowLod = max(lod + log2(SEA_DETAIL_SCALE), 0.0);
    float billows = Puffs(billowUv, billowLod);
    float n = shape + (billows - 0.5) * SEA_BILLOWS - max(rise, 0.0) * SEA_TAPER + max(-rise, 0.0) * SEA_SOLID;
    float edge = 1.0 - SEA_COVER;
    float d = smoothstep(edge, edge + SEA_SOFT_EDGE, n);
    if (d <= 0.0) {
        return SeaCloud(0.0, 0.0);
    }
    float body = textureLod(uCloudTex, shapeUv, max(lod, SEA_BODY_LOD)).r;
    float toward = textureLod(uCloudTex, shapeUv + toSun * SEA_SUN_REACH, max(lod, SEA_BODY_LOD)).r;
    // How far the point lies below its own heap's top, so each is lit from its top down
    float below = clamp((n - edge) * SEA_DEPTH, 0.0, 1.0);
    return SeaCloud(d, SeaShade(billows, toward - body, below) * SEA_SHADE);
}

vec4 Bank(int i, vec3 dir, float sceneDist, float pixelAngle, vec2 toSun, float sunGlow) {
    float radius = uSeaRadius[i], crestY = uSeaCrestY[i];
    float t = HitBank(dir, radius);
    float shows = t > 0.0 ? SeaShows(sceneDist, t) : 0.0;
    vec3 pos = uEye + dir * t;
    float riseRange = SEA_RISE * uSeaTallness;
    float height = (pos.y - crestY) / radius;
    float rise = height / riseRange;
    // Past this even the thickest shapes, tapered, fall short
    float top = (1.0 + 0.5 * SEA_BILLOWS - (1.0 - SEA_COVER)) / SEA_TAPER;
    if (shows <= 0.0 || rise > top || pos.y < uSeaFloorY) {
        return vec4(0.0);
    }
    vec2 around = pos.xz - uSeaCenter;
    float across = SEA_REPEATS[i] / (2.0 * PI);
    float up = across / (SEA_ASPECT * uSeaTallness);
    vec2 uv = vec2((atan(around.x, around.y) + uSeaTurn[i].x) * across, height * up) + SEA_SEED[i];
    vec2 sunUv = toSun * vec2(across, up);
    sunUv /= max(length(sunUv), 1e-4);
    SeaCloud c = BankCloud(i, uv, rise, TexelLod(t * pixelAngle / radius * up), sunUv);
    float dissolve = smoothstep(uSeaFloorY, mix(uSeaFloorY, crestY, 0.6), pos.y);
    float far = 1.0 - float(i) / float(SEA_BANKS - 1);
    c.shade *= 1.0 - SEA_HAZE * far * far;
    return SeaColor(c, c.d * dissolve * shows, sunGlow);
}

// The cloud the banks rise from, seen from above
vec4 SeaFloor(vec3 dir, float sceneDist, float pixelAngle, float sunGlow) {
    float t = (uSeaFloorY - uEye.y) / min(dir.y, -1e-4);
    float shows = 0.0;
    if (dir.y < 0.0 && t > 0.0) {
        shows = SeaShows(sceneDist, t) * (1.0 - smoothstep(SEA_FLOOR_FROM, SEA_FLOOR_TO, t));
    }
    if (shows <= 0.0) {
        return vec4(0.0);
    }
    vec2 xz = uEye.xz + dir.xz * t;
    float lod = TexelLod(t * pixelAngle / max(-dir.y, 0.05) / uSeaTileSize);
    vec2 uv = (xz + uCloudOffset) / uSeaTileSize;
    vec2 toSun = uLightDir.xz / max(length(uLightDir.xz), 1e-3) * SEA_SUN_REACH;
    float shape = textureLod(uCloudTex, uv, max(lod, SEA_SHAPE_LOD)).r;
    vec2 billowUv = (xz + uCloudDetailOffset) / uSeaTileSize * SEA_FLOOR_DETAIL;
    float billowLod = max(lod + log2(SEA_FLOOR_DETAIL), 0.0);
    float body = textureLod(uCloudTex, uv, max(lod, SEA_BODY_LOD)).r;
    float toward = textureLod(uCloudTex, uv + toSun, max(lod, SEA_BODY_LOD)).r;
    // Far off, where it is seen edge on, only its lit tops show
    float near = 1.0 - smoothstep(0.3, 1.0, t / SEA_FLOOR_FROM);
    SeaCloud c = SeaCloud(1.0, SeaShade(Puffs(billowUv, billowLod), toward - body, 1.1 - shape) * SEA_SHADE * near);
    return SeaColor(c, shows, sunGlow);
}

void main() {
    float depth = texelFetch(uSceneDepth, ivec2(gl_FragCoord.xy), 0).r;
    ViewRay ray = RayThrough(gl_FragCoord.xy, depth);
    float pixelAngle = max(length(dFdx(ray.dir)), length(dFdy(ray.dir)));
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(0.0);
        return;
    }
    vec2 toSun = ToSunAngles(ray.dir);
    float sunGlow = TowardSun(ray.dir, 4.0);
    vec4 clouds = SeaFloor(ray.dir, ray.dist, pixelAngle, sunGlow);
    for (int i = 0; i < SEA_BANKS; i++) {
        clouds = Over(Bank(i, ray.dir, ray.dist, pixelAngle, toSun, sunGlow), clouds);
    }
    fragColor = clouds;
}
)";

} // namespace Fast::PostFxShaders
