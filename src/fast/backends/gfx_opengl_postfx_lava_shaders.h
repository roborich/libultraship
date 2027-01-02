#pragma once

// Built-in GLSL for lava. See gfx_opengl_postfx_shaders.h for how programs are put together.

namespace Fast::PostFxShaders {

// The light the pools throw into the room (PostFxLavaMap::light)
static const char* kLavaLight = R"(
#ifdef GL_ES
precision highp sampler3D;
#endif
uniform sampler3D uLavaLightMap;
uniform vec3 uLavaLightMin;
uniform vec3 uLavaLightSize; // 1 / its size in world units
uniform vec3 uLavaLight;     // Its color and strength, 0 without lava

// xyz = the way it comes from, as long as it is strong, w = the light from all around
vec4 LavaLightAt(vec3 p) {
    vec3 uvw = (p - uLavaLightMin) * uLavaLightSize;
    if (any(lessThan(uvw, vec3(0.0))) || any(greaterThan(uvw, vec3(1.0)))) {
        return vec4(0.0);
    }
    return textureLod(uLavaLightMap, uvw, 0.0);
}
)";

// Where the pools lie (PostFxLavaMap::shore)
static const char* kLavaShore = R"(
uniform sampler2D uLavaShore;
uniform vec4 uLavaShoreRect; // World x and z of its corner, 1 / its size in world units
uniform float uLavaY;
uniform float uLavaFacing; // 1 where the lava lies on the ground, -1 where it hangs overhead
uniform float uLavaTime;   // Seconds it has moved for, at Lava Flow Speed
uniform float uLavaGlow;

const float FAR_FROM_LAVA = -1000.0;

// World units to the nearest shore from above, negative outside the pools
float ShoreAt(vec2 xz) {
    vec2 uv = (xz - uLavaShoreRect.xy) * uLavaShoreRect.zw;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        return FAR_FROM_LAVA;
    }
    return textureLod(uLavaShore, uv, 0.0).r;
}

// What rock this hot shines with: dull red from about 0.2, orange, then yellow past 1
vec3 HotColor(float heat) {
    float h = max(heat, 0.0);
    vec3 red = vec3(1.9, 0.55 * h, 0.07 * h * h) * h * h;
    float white = max(h - 0.65, 0.0);
    return (red + vec3(1.6, 1.9, 0.5) * white * white) * uLavaGlow;
}
)";

// Lava in place of the game's, and its light on everything around it. Drawn over the lit world, blended with
// GL_ONE, GL_ONE_MINUS_SRC_ALPHA. Needs kLatticeNoise, kLavaLight and kLavaShore, and the sizes of the textures of its
// pattern, which the backend defines.
static const char* kLavaFs = R"(
uniform sampler2D uSceneColor;
uniform sampler2D uSceneDepth;
uniform sampler2D uBounceTex; // a = ambient occlusion
uniform float uAoStrength;
uniform float uLavaCrust;
uniform sampler2D uLavaCells; // Random values of the plates (PostFxLavaPattern)
uniform sampler2D uLavaChips;

layout(location = 0) out vec4 fragColor;
// What the composite keeps beside the lit world (kOpaqueCompositeFs): the lava lets nothing reflect over it, and is dry
layout(location = 1) out vec4 outKept;
layout(location = 2) out vec4 outWet;

const float PLATE_SIZE = 74.0;      // World units across the plates of crust
const float CHIP_SIZE = 23.0;       // ...and the smaller ones they crack into
const vec2 LAVA_DRIFT = vec2(2.6, 1.7); // World units a second all of it drifts
const float NEAR_EASE = 0.22;
const vec3 CRUST_COLOR = vec3(0.095, 0.074, 0.067);
const float BANK_WIDTH = 30.0;      // World units in from the pools' straight edges that the bank reaches
const float SHORE_CRUST = 34.0;     // World units from a shore within which more of it has cooled
const float RIM_REACH = 24.0;       // World units onto the ground past it that the rock glows
const float RIM_HEIGHT = 34.0;      // ...and up walls and what stands in it

// Hash4 of a cell
vec4 CellValues(vec2 cell) {
    return texelFetch(uLavaCells, ivec2(cell) & (LAVA_CELLS - 1), 0);
}

// How far a point lies from the edges between cells around points that sway in place, in cells, and a value of its cell
vec2 Cracks(vec2 p, float sway) {
    vec2 cell = floor(p);
    vec2 f = fract(p);
    vec2 nearest = vec2(0.0), toNearest = vec2(0.0);
    float best = 8.0, id = 0.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 o = vec2(x, y);
            vec4 h = CellValues(cell + o);
            vec2 d = o + 0.5 + 0.36 * sin(sway * (0.6 + 0.8 * h.z) + 2.0 * PI * h.xy) - f;
            float dist = dot(d, d);
            if (dist < best) {
                best = dist;
                nearest = o;
                toNearest = d;
                id = h.w;
            }
        }
    }
    float edge = 8.0;
    for (int y = -1; y <= 1; y++) {
        for (int x = -1; x <= 1; x++) {
            vec2 o = nearest + vec2(x, y);
            vec4 h = CellValues(cell + o);
            vec2 d = o + 0.5 + 0.36 * sin(sway * (0.6 + 0.8 * h.z) + 2.0 * PI * h.xy) - f;
            vec2 between = d - toNearest;
            float len2 = dot(between, between);
            if (len2 > 1e-4) {
                edge = min(edge, dot(0.5 * (toNearest + d), between * inversesqrt(len2)));
            }
        }
    }
    return vec2(edge, id);
}

// How far a point lies from the finer cracks, in chips. pixel: chips a pixel spans.
float ChipEdge(vec2 p, float pixel) {
    float lod = log2(max(pixel * float(LAVA_CHIP_TEXELS) / float(LAVA_CHIPS), 1.0));
    return textureLod(uLavaChips, p / float(LAVA_CHIPS), lod).r;
}

// Molten rock streaks along its currents, and is hottest in the middle of the cracks
vec3 Molten(vec2 bent, vec2 current, float middle) {
    vec2 flow = bent + (current.yx - 0.5) * 70.0;
    float streaks = LatticeNoise(flow / vec2(27.0, 15.0) + uLavaTime * 0.07) * 0.6 +
                    LatticeNoise(flow / vec2(10.0, 7.0) - uLavaTime * 0.1) * 0.4;
    return HotColor(0.48 + 0.62 * streaks + 0.16 * middle);
}

struct Crust {
    float edge; // How far in from the cracks around its plate, in plates
    float id;   // A random value of its plate
    float fine;
    float warm;
    float cooled;
};

// Rough rock, whose grain and the lips of its plates catch the glow of the cracks. It glows by the cracks around it and
// in the finer ones across it, which breathe, and is black elsewhere.
vec3 CrustColor(vec2 bent, Crust c, float pixel) {
    float grain = 0.5;
    if (pixel < 3.0) {
        grain = LatticeNoise(bent / 6.1) * 0.5 + LatticeNoise(bent / 2.7 + 5.0) * 0.5;
        grain = mix(0.5, grain, smoothstep(3.0, 0.7, pixel));
    }
    float fade = smoothstep(CHIP_SIZE * 0.25, CHIP_SIZE * 0.06, pixel);
    float chip = fade > 0.0 ? ChipEdge(bent / CHIP_SIZE + c.id * 7.0, pixel / CHIP_SIZE) : 0.5;
    float lip = exp(-abs(c.edge - 0.05) * 22.0);
    vec3 rock = CRUST_COLOR * (0.35 + 0.8 * c.id) * (0.25 + 1.5 * grain * (0.5 + c.fine)) *
                smoothstep(-0.05, 0.1, chip - (1.0 - fade) * 0.1);
    rock += vec3(0.5, 0.13, 0.035) * uLavaGlow * grain * grain * lip;

    float pulse = 0.6 + 0.4 * sin(uLavaTime * (0.35 + 0.4 * c.id) + c.id * 40.0);
    float chips = smoothstep(0.1, 0.0, chip + grain * 0.03) * fade * pulse * mix(0.25, 0.75, c.warm);
    float seep = exp(-max(c.edge, 0.0) * 13.0) * 0.5;
    float heat = max(seep, chips * (1.0 - 0.6 * c.cooled)) * (0.75 + 0.5 * grain) + 0.05 * c.warm;
    return rock + HotColor(heat);
}

// The lava at xz, shore world units in from its edge. pixel: world units a pixel spans there, which detail finer than
// fades out at.
vec3 Lava(vec2 xz, float shore, float pixel) {
    vec2 at = xz + LAVA_DRIFT * uLavaTime;
    // Slow currents bend the plates' outlines and stretch what is molten
    vec2 current = vec2(LatticeNoise(at / 61.0 + uLavaTime * 0.021), LatticeNoise(at / 57.0 + 19.7 - uLavaTime * 0.018));
    vec2 fine = vec2(LatticeNoise(at / 13.0), LatticeNoise(at / 12.0 + 7.3));
    vec2 bent = at + (current - 0.5) * 46.0 + (fine - 0.5) * 9.0;

    // Wide patches where less of it has cooled, and more at the shores
    float warm = LatticeNoise(at / 190.0 + uLavaTime * 0.012) * 0.65 + LatticeNoise(at / 83.0 - uLavaTime * 0.016) * 0.35;
    float cooled = 1.0 - smoothstep(0.0, SHORE_CRUST, shore + (fine.x - 0.5) * 22.0);
    float open = clamp(1.0 - uLavaCrust + (warm - 0.5) * 0.9 - cooled * 0.3, 0.0, 1.0);
    open *= smoothstep(1.0, 0.9, uLavaCrust) * 0.9 + 0.1;

    vec2 plate = Cracks(bent / PLATE_SIZE, uLavaTime * 0.16);
    // No crust at all without any Crust
    float crackWidth = mix(0.012, 0.3, open * open) + 0.5 * smoothstep(0.12, 0.0, uLavaCrust);
    float soft = 0.022 + pixel / PLATE_SIZE;
    float crust = smoothstep(crackWidth - soft, crackWidth + soft, plate.x + (fine.y - 0.5) * 0.05);

    vec3 molten = crust < 1.0 ? Molten(bent, current, smoothstep(crackWidth, 0.0, plate.x)) : vec3(0.0);
    if (crust <= 0.0) {
        return molten;
    }
    Crust c = Crust(plate.x - crackWidth, plate.y, fine.y, warm, cooled);
    return mix(molten, CrustColor(bent, c, pixel), crust);
}

// How far a point lies in from the bank, a ragged line within the pools' straight edges, and negative beyond it
float BankAt(vec3 pos, float shore) {
    vec2 at = pos.xz + pos.y * 0.4;
    float ragged = LatticeNoise(at / 31.0) * 0.55 + LatticeNoise(at / 12.0 + 3.3) * 0.3 + LatticeNoise(at / 4.5) * 0.15;
    return shore + 3.0 - BANK_WIDTH * ragged;
}

// How hot the rock of the bank glows, and what stands in the lava where it meets it
float RimHeat(vec3 pos, float bank, float above) {
    float broken = LatticeNoise((pos.xz + pos.y * 0.7) / 15.0) * 0.6 + LatticeNoise((pos.xz - pos.y) / 5.0) * 0.4;
    float outward = exp(min(bank, 0.0) * 2.4 / (RIM_REACH * (0.3 + 1.2 * broken)));
    float height = exp(-max(above - 4.0, 0.0) * 4.0 / RIM_HEIGHT);
    return outward * height * (0.3 + 0.65 * broken);
}

// The bank, where the lava has set: rock as dark as the scorched ground it runs out into
vec3 Bank(vec3 pos, float bank) {
    float grain = LatticeNoise(pos.xz / 7.0) * 0.5 + LatticeNoise(pos.xz / 2.9) * 0.5;
    return CRUST_COLOR * (0.3 + 1.6 * grain * grain) + LavaLightAt(pos).w * uLavaLight * 0.05 * grain +
           HotColor(RimHeat(pos, bank, 0.0));
}

vec3 LavaLitSurface(ivec2 p, vec4 pos, vec3 color, float shore) {
    vec4 light = LavaLightAt(pos.xyz);
    if (light.w <= 0.0 || Peak(uLavaLight) <= 0.0) {
        return vec3(0.0);
    }
    GBufferTexel g = GBufferAt(p);
    bool litModel;
    vec3 n = MappedNormal(g, SurfaceNormal(uSceneDepth, p, pos, litModel));
    // Light from so wide a source wraps around what it lights
    float lit = max(dot(n, light.xyz), 0.0) * 0.85 + light.w * 0.15;
    // Eased where it is strongest, so that what stands in the lava keeps its texture
    lit /= 1.0 + NEAR_EASE * lit * Peak(uLavaLight);
    float ao = mix(1.0, texelFetch(uBounceTex, min(p / 2, textureSize(uBounceTex, 0) - 1), 0).a, uAoStrength);
    vec3 total = color * uLavaLight * lit * ao * MappedAo(g);
    Material mat = MaterialFrom(g, p, color);
    if (mat.valid) {
        vec3 dir = normalize(light.xyz + vec3(0.0, 1e-4, 0.0));
        total += SpecularLobe(n, normalize(uEye - pos.xyz), dir, max(mat.alpha, 0.25), mat.f0) * uLavaLight *
                 (length(light.xyz) * uSpecularStrength * ao);
    }
    return total;
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    fragColor = outKept = outWet = vec4(0.0);
    float depth = texelFetch(uSceneDepth, p, 0).r;
    if (OutsideViewport(gl_FragCoord.xy) || IsSky(depth)) {
        return;
    }
    vec4 pos = UnprojectDepth(vec2(p) + 0.5, depth);
    float shore = ShoreAt(pos.xz);
    float above = (pos.y - uLavaY) * uLavaFacing;
    float fogKeep = 1.0 - FogFactor(pos.xyz);
    // Depth is coarser the farther off it is
    float level = 1.0 + pos.w * 0.0015;
    if (shore > -4.0 && abs(above) < level) {
        float facing = abs(normalize(uEye - pos.xyz).y);
        float pixel = pos.w * 1.2 / uViewport.w / max(facing, 0.15);
        float bank = BankAt(pos.xyz, shore);
        float edge = max(pixel, 1.5);
        vec3 lava = mix(Bank(pos.xyz, bank), Lava(pos.xz, bank, pixel), smoothstep(-edge, edge, bank));
        fragColor = vec4(lava * fogKeep + uFogColor * (1.0 - fogKeep), 1.0);
        outKept = vec4(1.0, 64.0 / 255.0, 0.0, 1.0); // No caustics (CAUSTIC_KEPT_SCALE)
        outWet = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec3 color = texelFetch(uSceneColor, p, 0).rgb;
    color -= FogPart(color, 1.0 - fogKeep);
    vec3 added = LavaLitSurface(p, pos, color, shore);
    float scorched = 0.0;
    if (shore > -RIM_REACH * 2.0 && above > -8.0 && above < RIM_HEIGHT * 2.0) {
        float rim = RimHeat(pos.xyz, BankAt(pos.xyz, shore), above);
        // Burnt black by the pools' edges
        scorched = 0.85 * exp(min(shore, 0.0) * 2.5 / RIM_REACH) * exp(-max(above, 0.0) * 3.0 / RIM_HEIGHT);
        added = added * (1.0 - 0.6 * scorched) + HotColor(rim) * fogKeep;
    }
    fragColor = vec4(added, scorched);
}
)";

// The hot air over the lava wavers what is seen through it, for kFinalFs with HEAT_SHIMMER. Needs kLatticeNoise and
// kLavaShore.
static const char* kLavaShimmer = R"(
uniform sampler2D uFrontDepth;
uniform float uLavaShimmer;

const int HEAT_STEPS = 3;
const float HEAT_REACH = 1600.0; // World units from the eye it still shows within
const float HEAT_HEIGHT = 280.0; // World units over the lava that the air is hot, thinning on the way
const float HEAT_MARGIN = 60.0;  // ...and past the shores
const float SHIMMER = 0.0042;    // Of the view's height, how far it shifts what is behind at most

// The stretch of a ray in the box of air over the pools, x = start, y = end, empty where it misses it
vec2 HotStretch(vec3 dir) {
    vec2 corner = uLavaShoreRect.xy, size = 1.0 / uLavaShoreRect.zw;
    vec2 heights = uLavaY + uLavaFacing * vec2(0.0, HEAT_HEIGHT);
    vec3 low = vec3(corner.x, min(heights.x, heights.y), corner.y);
    vec3 high = vec3(corner.x + size.x, max(heights.x, heights.y), corner.y + size.y);
    vec3 along = mix(vec3(1e-5), dir, greaterThan(abs(dir), vec3(1e-5)));
    vec3 a = (low - uEye) / along, b = (high - uEye) / along;
    vec3 near = min(a, b), far = max(a, b);
    return vec2(max(max(near.x, near.y), max(near.z, 0.0)), min(min(far.x, far.y), min(far.z, HEAT_REACH)));
}

// How much hot air the view looks through, 0 to 1, and how far off the middle of it lies
vec2 HotAir(vec3 dir, vec2 stretch) {
    float len = (stretch.y - stretch.x) / float(HEAT_STEPS);
    float heat = 0.0, middle = 0.0;
    for (int i = 0; i < HEAT_STEPS; i++) {
        float t = stretch.x + len * (float(i) + 0.5);
        vec3 p = uEye + dir * t;
        float above = (p.y - uLavaY) * uLavaFacing / HEAT_HEIGHT;
        float w = smoothstep(-HEAT_MARGIN, 30.0, ShoreAt(p.xz)) * (1.0 - above) * (1.0 - above);
        heat += w;
        middle += w * t;
    }
    return vec2(clamp(heat * len / 200.0, 0.0, 1.0), middle / max(heat, 1e-4));
}

// Where a pixel is seen through the hot air
vec2 ThroughHeat(vec2 fragCoord) {
    if (uLavaShimmer <= 0.0) {
        return fragCoord;
    }
    // Most of the view misses it, which the direction alone tells
    vec3 dir = RayThrough(fragCoord, 0.5).dir;
    vec2 stretch = HotStretch(dir);
    if (stretch.y <= stretch.x) {
        return fragCoord;
    }
    float dist = RayThrough(fragCoord, texelFetch(uFrontDepth, ivec2(fragCoord), 0).r).dist;
    stretch.y = min(stretch.y, dist);
    if (stretch.y <= stretch.x) {
        return fragCoord;
    }
    vec2 air = HotAir(dir, stretch);
    if (air.x <= 0.01) {
        return fragCoord;
    }
    // Ripples that rise with the air, in the world, so they hold still as the camera turns
    vec3 at = uEye + dir * air.y;
    vec2 q = vec2(at.x * 0.8 + at.z * 0.6, at.y * 0.55 * uLavaFacing - uTime * 46.0);
    vec2 wave = vec2(LatticeNoise(q / 17.0), LatticeNoise(q / 17.0 + 31.4)) * 0.65 +
                vec2(LatticeNoise(q / 7.0 + 11.0), LatticeNoise(q / 7.0 + 53.1)) * 0.35 - 0.5;
    // Closer air shifts what is behind it further
    float amount = uLavaShimmer * SHIMMER * air.x * clamp(500.0 / max(air.y, 1.0), 0.3, 1.5);
    vec2 to = fragCoord + wave * 2.0 * amount * uViewport.w;
    to = clamp(to, uViewport.xy + 0.5, uViewport.xy + uViewport.zw - 0.5);
    // What stands before the hot air is seen as it is, and isn't smeared over what is behind it
    float behind = RayThrough(to, texelFetch(uFrontDepth, ClampPixel(ivec2(to)), 0).r).dist;
    return behind >= min(air.y, dist * 0.9) ? to : fragCoord;
}
)";

// Embers that rise from the pools and burn out, or fall where the lava hangs overhead. Each lives its life over again
// from somewhere new. LAVA_EMBERS is defined by the backend, which draws that many instances. Needs kNoise,
// kPreludeCore and kLavaShore.
static const char* kLavaEmbersVs = R"(
uniform vec2 uJitter; // TAA's, which they are drawn too late for
uniform vec2 uViewportSize;
uniform float uLavaEmbers; // Share of them that show
out vec2 vCorner;
out float vDist;
out vec3 vLight;

const float EMBER_RISE = 46.0;            // World units a second
const vec2 EMBER_LIFE = vec2(2.6, 6.0);   // Seconds
const vec2 EMBER_RADIUS = vec2(0.45, 1.1); // World units
const float EMBER_MIN_PIXELS = 0.8;       // Smaller ones grow to this radius and dim to match
const float EMBER_BRIGHTNESS = 2.4;

// A place on the lava for an ember, w = 1 where one was found in a few tries
vec3 EmberStart(vec2 seed) {
    for (int i = 0; i < 4; i++) {
        vec2 at = uLavaShoreRect.xy + vec2(Hash12(seed + float(i) * 3.7), Hash12(seed + float(i) * 5.3 + 11.0)) /
                                          uLavaShoreRect.zw;
        if (ShoreAt(at) > 6.0) {
            return vec3(at, 1.0);
        }
    }
    return vec3(0.0);
}

void main() {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    vCorner = vec2((gl_VertexID & 1) != 0 ? 1.0 : -1.0, (gl_VertexID & 2) != 0 ? 1.0 : -1.0);
    vDist = 0.0;
    vLight = vec3(0.0);
    float id = float(gl_InstanceID);
    vec4 h = Hash4(vec2(id, 7.0));
    if (id >= uLavaEmbers * float(LAVA_EMBERS)) {
        return;
    }
    float life = mix(EMBER_LIFE.x, EMBER_LIFE.y, h.x);
    float lives = uTime / life + h.y;
    float age = fract(lives);
    vec3 start = EmberStart(vec2(id, mod(floor(lives), 977.0)));
    if (start.z < 0.5) {
        return;
    }
    // Hot air lifts it less the higher it gets, on eddies that carry it aside
    float seconds = age * life;
    float rise = EMBER_RISE * (0.6 + 0.8 * h.z) * seconds * (1.0 - 0.3 * age);
    vec2 eddy = (sin(uTime * vec2(0.9, 1.1) * (0.6 + h.zw) + h.wx * 40.0) + 0.5 * sin(uTime * 2.7 + h.yz * 60.0)) *
                (4.0 + 15.0 * age);
    vec3 world = vec3(start.x + eddy.x, uLavaY + (2.0 + rise) * uLavaFacing, start.y + eddy.y);

    vec3 toEye = uEye - world;
    float dist = length(toEye);
    vec3 dir = toEye / max(dist, 1e-3);
    vec3 right = normalize(cross(vec3(0.0, 1.0, 0.0), dir) + vec3(1e-5, 0.0, 0.0));
    vec3 up = cross(dir, right);
    vec4 center = uViewProj * vec4(world, 1.0);
    if (center.w <= 1.0) {
        return;
    }
    float radius = mix(EMBER_RADIUS.x, EMBER_RADIUS.y, h.w * h.w) * (1.0 - 0.5 * age);
    vec4 edge = uViewProj * vec4(world + up * radius, 1.0);
    float pixels = length((edge.xy / edge.w - center.xy / center.w) * uViewportSize * 0.5);
    float grow = max(1.0, EMBER_MIN_PIXELS / max(pixels, 1e-4));
    float flicker = 0.7 + 0.3 * sin(uTime * (9.0 + 8.0 * h.x) + h.y * 50.0);
    float burning = smoothstep(0.0, 0.06, age) * (1.0 - smoothstep(0.55, 1.0, age));
    vDist = dist;
    vLight = HotColor(mix(1.0, 0.55, age)) * (EMBER_BRIGHTNESS * burning * flicker / grow);
    gl_Position = uViewProj * vec4(world + (right * vCorner.x + up * vCorner.y) * radius * grow * 2.0, 1.0);
    gl_Position.xy -= uJitter * gl_Position.w;
}
)";

// Needs kThroughAir
static const char* kLavaEmbersFs = R"(
in vec2 vCorner;
in float vDist;
in vec3 vLight;
uniform sampler2D uFrontDepth;

out vec4 fragColor;

void main() {
    ivec2 p = ClampPixel(ivec2(gl_FragCoord.xy));
    float sceneDist = RayThrough(gl_FragCoord.xy, texelFetch(uFrontDepth, p, 0).r).dist;
    float shown = smoothstep(0.0, 4.0, sceneDist - vDist) * ShownThroughAir(p / 2, vDist, sceneDist);
    fragColor = vec4(vLight * (exp(-4.0 * dot(vCorner, vCorner)) * shown), 0.0);
}
)";

} // namespace Fast::PostFxShaders
