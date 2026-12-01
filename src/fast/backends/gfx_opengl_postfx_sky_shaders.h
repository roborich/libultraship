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

// 0 for clear air to 1 for the thickest cloud, from the shapes and billows mixed, as cover cuts them out
float CloudEdgeDensity(float n, float softEdge) {
    float edge = 1.0 - uCloudCover;
    return smoothstep(edge - 0.02, edge + softEdge, n);
}

// ...and toward full cover the gaps close into one sheet
float CloudDensityOf(float n, float softEdge) {
    return mix(CloudEdgeDensity(n, softEdge), 1.0, smoothstep(0.85, 1.0, uCloudCover));
}

float CloudDensityFrom(float shape, float billows) {
    return CloudDensityOf(mix(shape, billows, CLOUD_BILLOWS), CLOUD_SOFT_EDGE);
}

// From the shapes alone, for what only sees the clouds blurred: their shadows, and the light inside them. The billows
// stand in at their average.
float CloudShapeDensity(vec2 xz, float lod) {
    return CloudDensityFrom(textureLod(uCloudTex, CloudUvAt(xz).shape, lod).r, 0.5);
}

// The Sky Dome's clouds stand in rings around the eye, each a band of heaps sitting on one base line, as a field of
// clouds at one distance would. Nearer rings sit higher, with bigger clouds, and are drawn over the farther ones, so
// clouds overlap instead of merging. Each ring stands at a faux distance, which moves its clouds across the sky as the
// wind carries them and the eye moves, and places their shadows. Per ring, far to near: repeats of the shapes around
// the sky (whole, so they meet behind the eye), radians a heap can rise above its base, and how far the haze takes it.
const int DOME_RINGS = 3;
const vec3 DOME_RING[DOME_RINGS] = vec3[](vec3(6.0, 0.175, 1.0), vec3(4.0, 0.314, 0.5), vec3(2.0, 0.524, 0.0));
const vec2 DOME_RING_SEED[DOME_RINGS] = vec2[](vec2(0.37, 0.11), vec2(0.71, 0.53), vec2(0.13, 0.89));
const float DOME_HEAP_WIDTH = 0.6; // Heaps are this many times as tall as wide at the default tallness
const float DOME_WANDER = 0.044;   // Radians a ring's base line drifts up and down around the sky
const float DOME_TAPER = 0.6;      // How quickly heaps narrow as they rise
const float DOME_COVER_BIAS = 0.1; // Tapering leaves less sky clouded than the layer at the same cover
const float DOME_SOFT_EDGE = 0.12;
const float DOME_BILLOWS = 0.35; // How far the billows push a heap's outline in and out
const float DOME_HAZE = 0.35;    // Share of a ring's opacity the haze takes at its farthest

uniform bool uCloudDome;             // Rings of upright clouds around the horizon instead of a flat layer
uniform float uCloudTallness;        // How tall the rings' clouds heap, relative to the default
uniform vec2 uCloudRing[DOME_RINGS]; // Elevation of each ring's base line, and its faux distance
// Each ring's clouds drift in two copies taking turns, so none is carried far enough to pile its clouds up on one
// side of the eye and stretch them out on the other: world xz the copy's clouds have moved against the eye, where
// along the shapes it started, and its share
uniform vec4 uCloudRingCopy[DOME_RINGS * 2];

// The dome's heaps show only against the sky, rising out of the haze over the horizon and thinning out before
// straight up
float DomeFade(float up) {
    return smoothstep(-0.01, 0.06, up) * (1.0 - smoothstep(0.8, 0.97, up));
}

// Where a direction falls on one ring: how far along its shapes in each copy, how far up them, each copy's share,
// how far up its heaps (0 at their base, 1 at the most they rise), and the scales from radians of azimuth and
// elevation to texture units
struct RingPoint {
    vec2 u;
    float v;
    vec2 share;
    float rise;
    vec2 scale;
    float riseRange;
};

// How far up its heaps a ring can show any cloud at this cover: where even the thickest shapes, tapered, fall short
float RingTop() {
    float thickest = 1.0 + DOME_COVER_BIAS + 0.5 * DOME_BILLOWS;
    return (thickest - (1.0 - uCloudCover) + 0.02) / DOME_TAPER;
}

// Where along the shapes a copy shows at an azimuth: a cloud carried across the line of sight moves round the ring by
// the distance carried over the ring's distance
float CopyAlong(int i, int copy, float azimuth, float across) {
    vec4 c = uCloudRingCopy[i * 2 + copy];
    vec2 east = vec2(cos(azimuth), -sin(azimuth));
    return (azimuth - dot(c.xy, east) / uCloudRing[i].y) * across + c.z + DOME_RING_SEED[i].x;
}

// The two copies' samples mixed by their shares, spread back out as far as one copy's so the heaps don't thin
// mid-fade
float MixCopies(float a, float b, vec2 share) {
    return 0.5 + dot(vec2(a, b) - 0.5, share) / max(length(share), 1e-4);
}

RingPoint OnRing(int i, vec2 angles) {
    vec3 ring = DOME_RING[i];
    float riseRange = ring.y * uCloudTallness;
    float across = ring.x / (2.0 * 3.14159265);
    float up = across / cos(uCloudRing[i].x + riseRange * 0.3) / (DOME_HEAP_WIDTH * uCloudTallness);
    vec2 u = vec2(CopyAlong(i, 0, angles.x, across), CopyAlong(i, 1, angles.x, across));
    vec2 share = vec2(uCloudRingCopy[i * 2].w, uCloudRingCopy[i * 2 + 1].w);
    float seed = DOME_RING_SEED[i].y;
    vec2 wander = vec2(textureLod(uCloudTex, vec2(u.x * 0.5, seed + 0.5), 4.0).r,
                       textureLod(uCloudTex, vec2(u.y * 0.5, seed + 0.5), 4.0).r);
    float base = uCloudRing[i].x + (dot(wander, share) - 0.5) * DOME_WANDER;
    return RingPoint(u, seed + (angles.y - base) * up, share, (angles.y - base) / riseRange, vec2(across, up),
                     riseRange);
}

bool RingShows(RingPoint p) {
    return p.rise >= -0.15 && p.rise <= RingTop();
}

// The ring's texture at a point of it, scaled and offset, read at a blur level, both copies mixed
vec2 RingLod(RingPoint p, float scale, vec2 offset, float lod) {
    vec2 a = p.share.x > 0.0 ? textureLod(uCloudTex, vec2(p.u.x, p.v) * scale + offset, lod).rg : vec2(0.5);
    vec2 b = p.share.y > 0.0 ? textureLod(uCloudTex, vec2(p.u.y, p.v) * scale + offset, lod).rg : vec2(0.5);
    return vec2(MixCopies(a.r, b.r, p.share), MixCopies(a.g, b.g, p.share));
}

// 0 for clear sky to 1 for the thickest of a ring's heaps, from their shapes and billows, tapering as they rise
float RingDensity(RingPoint p, float shape, float billows) {
    float n = shape + DOME_COVER_BIAS + (billows - 0.5) * DOME_BILLOWS - max(p.rise, 0.0) * DOME_TAPER;
    // Flat bottoms, roughened only slightly by the billows
    n -= 2.0 * (1.0 - smoothstep(-0.06, 0.0, p.rise + (billows - 0.5) * 0.05));
    // The heaps keep their shapes at any cover, swelling and merging; the overcast behind them closes the sky
    return CloudEdgeDensity(n, DOME_SOFT_EDGE);
}

float RingOpacity(int i, float d) {
    return (1.0 - exp(-d * 4.0)) * (1.0 - DOME_RING[i].z * DOME_HAZE);
}

// Where the sun's ray from a point meets a ring, as seen from the eye: the sun's own direction, moved by how far the
// point is from the eye over the ring's distance
vec2 RingSunAngles(vec3 pos, float dist) {
    vec3 q = pos - uEye;
    float level = max(length(uLightDir.xz), 1e-4);
    vec2 toward = uLightDir.xz / level;
    vec2 east = vec2(toward.y, -toward.x);
    float elevation = asin(clamp(uLightDir.y, -1.0, 1.0));
    return vec2(atan(uLightDir.x, uLightDir.z) + dot(q.xz, east) / dist,
                elevation + level * (level * q.y - uLightDir.y * dot(q.xz, toward)) / dist);
}

// Share of the sun a ring's heaps keep from a point, as blurred as the layer's shadows
float RingSunCover(int i, vec3 pos) {
    vec2 angles = RingSunAngles(pos, uCloudRing[i].y);
    // Far from the ring, which is most of the day, it isn't read at all
    float roughRise = (angles.y - uCloudRing[i].x) / (DOME_RING[i].y * uCloudTallness);
    if (roughRise < -0.5 || roughRise > RingTop() + 0.5) {
        return 0.0;
    }
    RingPoint p = OnRing(i, angles);
    if (!RingShows(p)) {
        return 0.0;
    }
    float d = RingDensity(p, RingLod(p, 1.0, vec2(0.0), CLOUD_SHADOW_LOD).r, 0.5);
    return RingOpacity(i, d) * DomeFade(sin(angles.y));
}

// The rings in front of the sun, so their shadows and shafts come only while it's low behind the heaps
float DomeSunCover(vec3 pos) {
    float clear = 1.0;
    for (int i = 0; i < DOME_RINGS; i++) {
        clear *= 1.0 - RingSunCover(i, pos);
    }
    return 1.0 - clear;
}

// Share of the sun or moon that the clouds let through to a point below them
float CloudShadow(vec3 pos) {
    if (uCloudCover <= 0.0 || uCloudShadowStrength <= 0.0) {
        return 1.0;
    }
    // A sky closing over spreads its light evenly instead, which the overcast grade stands in for
    float strength = uCloudShadowStrength * (1.0 - smoothstep(0.75, 1.0, uCloudCover));
    if (uCloudDome) {
        return 1.0 - strength * DomeSunCover(pos);
    }
    float above = uCloudBaseY - pos.y;
    if (above <= 0.0) {
        return 1.0;
    }
    vec2 xz = pos.xz + uLightDir.xz / max(uLightDir.y, 0.1) * above;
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

const float DOME_SHAPE_LOD = 1.5;      // Least mip the rings' shapes are read at, which rounds their outlines
const float DOME_DETAIL_SCALE = 3.0;   // Repeats of the billows per repeat of the shapes
const float DOME_FINE_SCALE = 3.0;     // ...and of the small puffs on them per repeat of the billows
const float DOME_FINE = 0.4;           // Share of the small puffs in the billows
const float DOME_BODY_LOD = 3.5;       // Mip of the blurred bodies that shade the heaps
const float DOME_SUN_REACH = 0.12;     // Repeats of the shapes toward the sun that shade a point of a heap
const float DOME_SHADE = 0.9;          // How deep the painted shade goes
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

CloudHit HitLayer(vec3 dir, float sceneDist) {
    float above = uCloudBaseY - uEye.y;
    float dy = abs(dir.y) < 1e-4 ? 1e-4 : dir.y;
    float maxT = uCloudTileSize * CLOUD_MAX_TILES;
    float t = above / dy;
    bool hit = uCloudCover > 0.0 && t > 0.0 && t < min(sceneDist, maxT);
    t = clamp(t, 0.0, maxT);
    return CloudHit(uEye.xz + dir.xz * t, t, hit);
}

// For the dome, xz holds the view direction's azimuth and elevation, and t the share of the heaps the fade leaves
CloudHit HitDome(vec3 dir, bool sky) {
    vec2 angles = vec2(atan(dir.x, dir.z), asin(clamp(dir.y, -1.0, 1.0)));
    return CloudHit(angles, DomeFade(dir.y), uCloudCover > 0.0 && sky);
}

CloudHit HitClouds(vec3 dir, float sceneDist, bool sky) {
    return uCloudDome ? HitDome(dir, sky) : HitLayer(dir, sceneDist);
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
    float silver = uHasSun > 0.5 ? pow(max(dot(dir, uLightDir), 0.0), 8.0) * (1.0 - d) * 1.5 : 0.0;
    vec3 color = mix(shade, uCloudLitColor * (1.0 + silver), 0.3 + 0.7 * sunlight);
    return color + uCloudFlash * (0.4 + 0.6 * d);
}

// A ring's blurred bodies, tapering as they rise, for what shades the heaps; toward the sun by `offset`
float RingBody(RingPoint p, vec2 offset) {
    float edge = 1.0 - uCloudCover;
    float rise = p.rise + offset.y / p.scale.y / p.riseRange;
    float n = RingLod(p, 1.0, offset, DOME_BODY_LOD).r - max(rise, 0.0) * DOME_TAPER;
    return smoothstep(edge - 0.15, edge + 0.25, n);
}

// How much of a heap is painted in shade: its middle, its lower part, and most of all the side away from the sun,
// in patches the billows edge
float RingShade(RingPoint p, vec2 toSunAngles, float billows) {
    vec2 toSun = toSunAngles * p.scale;
    toSun *= DOME_SUN_REACH / max(length(toSun), 1e-4);
    float between = 0.5 * (RingBody(p, toSun * 0.5) + RingBody(p, toSun));
    float paint = 0.4 * RingBody(p, vec2(0.0)) + 0.5 * between + 0.35 * (1.0 - clamp(p.rise, 0.0, 1.0)) +
                  (billows - 0.5) * 0.25;
    return smoothstep(0.35, 0.85, paint);
}

// The ring's texture with screen gradients, so far heaps read blurrier mips instead of shimmering
vec2 RingGrad(RingPoint p, float scale, vec2 offset, vec2 gx, vec2 gy) {
    gx *= scale;
    gy *= scale;
    vec2 a = p.share.x > 0.0 ? textureGrad(uCloudTex, vec2(p.u.x, p.v) * scale + offset, gx, gy).rg : vec2(0.5);
    vec2 b = p.share.y > 0.0 ? textureGrad(uCloudTex, vec2(p.u.y, p.v) * scale + offset, gx, gy).rg : vec2(0.5);
    return vec2(MixCopies(a.r, b.r, p.share), MixCopies(a.g, b.g, p.share));
}

// The billows, with small puffs on the big ones for the cauliflower outline
float RingBillows(RingPoint p, vec2 gx, vec2 gy) {
    float billows = RingGrad(p, DOME_DETAIL_SCALE, vec2(0.0), gx, gy).g;
    float puffs = RingGrad(p, DOME_DETAIL_SCALE * DOME_FINE_SCALE, vec2(0.5), gx, gy).g;
    return mix(billows, puffs, DOME_FINE);
}

// Which way the sun lies across the sky from a direction, in azimuth and elevation. Taken along the sky itself, so it
// turns smoothly through the point opposite the sun.
vec2 ToSunAngles(vec3 dir, vec2 angles) {
    vec3 east = vec3(cos(angles.x), 0.0, -sin(angles.x));
    vec2 level = dir.xz / max(length(dir.xz), 1e-4);
    vec3 up = vec3(-sin(angles.y) * level.x, cos(angles.y), -sin(angles.y) * level.y);
    return vec2(dot(uLightDir, east) / max(cos(angles.y), 1e-3), dot(uLightDir, up));
}

// The game's shade color, mostly kept to the lit color's hue, as the sky lights a cloud's shaded side
vec3 DomeShadeColor() {
    return mix(uCloudLitColor, uCloudShadeColor, 0.3) * 0.85;
}

// One ring's heaps where a view direction falls, premultiplied, a = coverage
vec4 RingClouds(int i, vec3 dir, vec2 angles, vec2 toSun, vec2 dx, vec2 dy) {
    RingPoint p = OnRing(i, angles);
    if (!RingShows(p)) {
        return vec4(0.0);
    }
    vec2 gx = dx * p.scale, gy = dy * p.scale;
    float lod = log2(max(length(gx), length(gy)) * float(textureSize(uCloudTex, 0).x));
    float billows = RingBillows(p, gx, gy);
    float d = RingDensity(p, RingLod(p, 1.0, vec2(0.0), max(lod, DOME_SHAPE_LOD)).r, billows);
    if (d <= 0.0) {
        return vec4(0.0);
    }
    float shade = RingShade(p, toSun, billows) * (0.5 + 0.5 * d) * DOME_SHADE;
    vec3 shadeColor = DomeShadeColor();
    // Light glows through toward the sun, least through the shaded parts
    float glow = uHasSun > 0.5 ? pow(max(dot(dir, uLightDir), 0.0), 4.0) * 0.6 * (1.0 - 0.6 * shade) : 0.0;
    vec3 color = mix(uCloudLitColor, shadeColor, shade) + uCloudLitColor * glow + uCloudFlash * (0.4 + 0.6 * d);
    float alpha = RingOpacity(i, d);
    return vec4(color * alpha, alpha);
}

// As the sky closes over, the flat layer's overcast sheet spreads behind the heaps, straight overhead too
vec4 DomeOvercast(vec3 dir, float sceneDist) {
    float amount = smoothstep(DOME_OVERCAST_FROM, 1.0, uCloudCover);
    CloudHit hit = HitLayer(dir, sceneDist);
    if (amount <= 0.0 || !hit.hit) {
        return vec4(0.0);
    }
    vec3 color = CloudColor(dir, 1.0, CloudSunlight(hit.xz, 1.0));
    float alpha = (1.0 - exp(-CLOUD_OPACITY)) * exp(-hit.t / (uCloudTileSize * CLOUD_FADE_TILES)) * amount;
    return vec4(color * alpha, alpha);
}

// The overcast, then the rings drawn far to near, each over the ones behind it
vec4 DomeClouds(vec3 dir, float sceneDist, CloudHit hit, vec2 dx, vec2 dy) {
    if (!hit.hit) {
        return vec4(0.0);
    }
    vec4 clouds = DomeOvercast(dir, sceneDist);
    if (hit.t <= 0.0) {
        return clouds;
    }
    vec2 toSun = ToSunAngles(dir, hit.xz);
    // Under a closed sky the heaps sink into the overcast, as the flat layer's gaps close
    float show = hit.t * (1.0 - DOME_OVERCAST_HIDES * smoothstep(0.85, 1.0, uCloudCover));
    for (int i = 0; i < DOME_RINGS; i++) {
        vec4 ring = RingClouds(i, dir, hit.xz, toSun, dx, dy) * show;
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
    CloudHit hit = HitClouds(ray.dir, ray.dist, IsSky(depth));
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
    vec4 clouds = uCloudDome ? DomeClouds(ray.dir, ray.dist, hit, dx, dy) : CloudLayer(ray.dir, hit, dx, dy);
    vec3 stars = IsSky(depth) ? Stars(ray.dir, pixelAngle) * (1.0 - clouds.a) : vec3(0.0);
    fragColor = vec4(clouds.rgb + stars, clouds.a);
}
)";

} // namespace Fast::PostFxShaders
