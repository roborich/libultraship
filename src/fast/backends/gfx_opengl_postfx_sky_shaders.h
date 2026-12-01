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

// 0 for clear air to 1 for the thickest cloud, from the shapes and billows mixed
float CloudDensityOf(float n, float softEdge) {
    float edge = 1.0 - uCloudCover;
    float d = smoothstep(edge - 0.02, edge + softEdge, n);
    // Toward full cover the gaps close into one sheet
    return mix(d, 1.0, smoothstep(0.85, 1.0, uCloudCover));
}

float CloudDensityFrom(float shape, float billows) {
    return CloudDensityOf(mix(shape, billows, CLOUD_BILLOWS), CLOUD_SOFT_EDGE);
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
uniform bool uCloudDome;      // Clouds stand around the horizon instead of lying in a flat layer
uniform float uCloudTallness; // How many times taller than wide the dome's clouds stand
uniform float uCloudDomeSpan; // Cloud units from straight up to the horizon on the dome
const int MAX_SKY_STARS = 16;
uniform int uNumStars;
uniform vec3 uStarDir[MAX_SKY_STARS];
uniform vec3 uStarColor[MAX_SKY_STARS];

out vec4 fragColor;

const float CLOUD_FADE_TILES = 4.0;  // Distance, in tile sizes, over which far clouds fade into the haze
const float CLOUD_MAX_TILES = 12.0;  // ...and past which the layer is left out
const float CLOUD_OPACITY = 3.5;
const float CLOUD_THICKNESS = 0.035; // Of a tile, for the light that reaches into the clouds from the side

// The dome's clouds are seen side on and close up: smooth shapes whose outlines the billows bulge in and out of, lit
// as heaps of rounded lobes. Lengths are in repeats of the shapes.
const float DOME_SHAPE_BLUR = 6.0;   // Times the mip the shapes would read, which smooths their ragged edges
const float DOME_DETAIL_SCALE = 3.0; // Repeats of the billows per repeat of the shapes
const float DOME_BILLOWS = 0.25;     // How far the billows push the outline in and out
const float DOME_SOFT_EDGE = 0.1;
const float DOME_LOBES = 0.06;       // How steeply the lobes bulge toward the eye
const float DOME_LOBE_STEP = 0.004;
const float DOME_SUN_REACH = 0.03;   // How far toward the sun light is shaded by cloud in its way
const float DOME_ABOVE = 0.05;       // How far above a point cloud keeps the sky's light off it

const float STAR_CELLS = 220.0; // Across each face of the cube the star field is laid out on
const float STAR_CHANCE = 0.045;
const vec3 MILKY_WAY_POLE = vec3(0.32, 0.25, 0.91);

// Where a view ray finds the clouds, in the units their texture is laid out in, and how much of them the haze
// toward the horizon leaves
struct CloudHit {
    vec2 xz;
    float fade;
    bool hit;
};

CloudHit HitLayer(vec3 dir, float sceneDist) {
    float above = uCloudBaseY - uEye.y;
    float dy = abs(dir.y) < 1e-4 ? 1e-4 : dir.y;
    float maxT = uCloudTileSize * CLOUD_MAX_TILES;
    float t = above / dy;
    bool hit = uCloudCover > 0.0 && t > 0.0 && t < min(sceneDist, maxT);
    t = clamp(t, 0.0, maxT);
    return CloudHit(uEye.xz + dir.xz * t, exp(-t / (uCloudTileSize * CLOUD_FADE_TILES)), hit);
}

// The sky laid flat on a disk, straight up at its center and the horizon at radius 1, keeping shapes' proportions
// except that they stand uCloudTallness times taller than wide. Without the stretch this is the stereographic
// projection; the stretch pinches shapes toward straight up, where the dome's clouds have thinned out.
vec2 DomePoint(vec3 dir) {
    float across = max(length(dir.xz), 1e-4);
    float r = pow(across / max(1.0 + dir.y, 1e-4), 1.0 / uCloudTallness);
    return dir.xz / across * r * uCloudDomeSpan;
}

// The dome's clouds rise out of the haze over the horizon and thin out before straight up, unless the sky is closing
// over
float DomeFade(float up) {
    float overhead = 1.0 - smoothstep(0.75, 0.95, up) * (1.0 - smoothstep(0.7, 0.95, uCloudCover));
    return smoothstep(0.0, 0.2, up) * overhead;
}

CloudHit HitDome(vec3 dir, bool sky) {
    bool hit = uCloudCover > 0.0 && sky && dir.y > 0.0;
    return CloudHit(DomePoint(dir), DomeFade(dir.y), hit);
}

CloudHit HitClouds(vec3 dir, float sceneDist, bool sky) {
    return uCloudDome ? HitDome(dir, sky) : HitLayer(dir, sceneDist);
}

// The dome's shapes with the billows bulging their outlines, before cover cuts them out
float DomeNoise(vec2 xz, vec2 dx, vec2 dy) {
    vec2 shapeUv = (xz + uCloudOffset) / uCloudTileSize;
    vec2 billowUv = (xz + uCloudDetailOffset) / uCloudTileSize * DOME_DETAIL_SCALE;
    float shape = textureGrad(uCloudTex, shapeUv, dx * DOME_SHAPE_BLUR, dy * DOME_SHAPE_BLUR).r;
    float billows = textureGrad(uCloudTex, billowUv, dx * DOME_DETAIL_SCALE, dy * DOME_DETAIL_SCALE).g;
    return shape + (billows - 0.5) * DOME_BILLOWS;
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

// A dome cloud's shapes alone, blurred, for what shades it
float DomeShapeDensity(vec2 xz) {
    return CloudDensityOf(textureLod(uCloudTex, (xz + uCloudOffset) / uCloudTileSize, 2.0).r, CLOUD_SOFT_EDGE);
}

// Share of the sun reaching a point of a dome cloud through the cloud between it and where the sun sits on the dome
float DomeSunReach(vec2 xz, vec2 toSun, float d) {
    float occlusion = d;
    for (int i = 1; i <= 3; i++) {
        occlusion += DomeShapeDensity(xz + toSun * (float(i) / 3.0));
    }
    return exp(-occlusion * 0.3);
}

// How a lobe faces the sun: the noise as heights bulging toward the eye, lit from the sun's side of the dome and
// from in front of or behind the cloud
float DomeLobeLight(vec3 dir, vec2 xz, float n, vec2 toSunDir, vec2 dx, vec2 dy) {
    float step = uCloudTileSize * DOME_LOBE_STEP;
    vec2 slope = vec2(DomeNoise(xz + vec2(step, 0.0), dx, dy) - n, DomeNoise(xz + vec2(0.0, step), dx, dy) - n);
    vec3 normal = normalize(vec3(-slope / DOME_LOBE_STEP * DOME_LOBES, 1.0));
    float towardEye = -dot(dir, uLightDir);
    vec3 light = vec3(toSunDir * sqrt(max(1.0 - towardEye * towardEye, 0.0)), towardEye);
    return clamp(dot(normal, light) * 0.4 + 0.6, 0.0, 1.0);
}

// Painted in the same colors as the layer: the sky's light from above, less under cloud, and the sun's on the lobes
// facing it. Light glows through toward the sun, most where the cloud is thin.
vec3 DomeCloudColor(vec3 dir, vec2 xz, float n, float d, vec2 dx, vec2 dy) {
    vec2 toSun = DomePoint(uLightDir) - xz;
    float dist = max(length(toSun), 1e-3);
    vec2 toSunDir = toSun / dist;
    toSun = toSunDir * min(dist, uCloudTileSize * DOME_SUN_REACH);
    float sunlight = DomeSunReach(xz, toSun, d) * DomeLobeLight(dir, xz, n, toSunDir, dx, dy);
    vec2 up = -xz / max(length(xz), 1e-3);
    float above = DomeShapeDensity(xz + up * uCloudTileSize * DOME_ABOVE);
    float sky = 0.62 + 0.2 * (1.0 - above);
    float glow = uHasSun > 0.5 ? pow(max(dot(dir, uLightDir), 0.0), 3.0) * (1.4 - d) : 0.0;
    vec3 shade = mix(uCloudLitColor, uCloudShadeColor, 0.4);
    return shade * sky + uCloudLitColor * (sunlight * 0.45 + glow) + uCloudFlash * (0.4 + 0.6 * d);
}

// How thick the clouds are where a view ray finds them, and their color there
struct CloudLook {
    float d;
    vec3 color;
};

CloudLook LayerLook(vec3 dir, vec2 xz, vec2 dx, vec2 dy) {
    float d = CloudDensityGrad(xz, dx, dy);
    return CloudLook(d, d > 0.0 ? CloudColor(dir, d, CloudSunlight(xz, d)) : vec3(0.0));
}

CloudLook DomeLook(vec3 dir, vec2 xz, vec2 dx, vec2 dy) {
    float n = DomeNoise(xz, dx, dy);
    float d = CloudDensityOf(n, DOME_SOFT_EDGE);
    return CloudLook(d, d > 0.0 ? DomeCloudColor(dir, xz, n, d, dx, dy) : vec3(0.0));
}

// Premultiplied cloud color, a = coverage
vec4 CloudLayer(vec3 dir, CloudHit hit, vec2 dx, vec2 dy) {
    if (!hit.hit) {
        return vec4(0.0);
    }
    CloudLook look = uCloudDome ? DomeLook(dir, hit.xz, dx, dy) : LayerLook(dir, hit.xz, dx, dy);
    // Far clouds fade into the game's own sky at the horizon
    float alpha = (1.0 - exp(-look.d * CLOUD_OPACITY)) * hit.fade;
    return vec4(look.color * alpha, alpha);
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
    vec2 uv = CloudUvAt(hit.xz).shape;
    vec2 dx = dFdx(uv), dy = dFdy(uv);
    float pixelAngle = max(length(dFdx(ray.dir)), length(dFdy(ray.dir)));
    if (OutsideViewport(gl_FragCoord.xy)) {
        fragColor = vec4(0.0);
        return;
    }
    vec4 clouds = CloudLayer(ray.dir, hit, dx, dy);
    vec3 stars = IsSky(depth) ? Stars(ray.dir, pixelAngle) * (1.0 - clouds.a) : vec3(0.0);
    fragColor = vec4(clouds.rgb + stars, clouds.a);
}
)";

} // namespace Fast::PostFxShaders
