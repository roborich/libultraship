#pragma once

// GLSL for how wet the opaque world is, decided once as it is lit: rain, the banks and beds of water, and the spray of
// waterfalls. The composite darkens it for all of them and keeps the result for the reflections laid over it later.

namespace Fast::PostFxShaders {

// After kFallDamp
static const char* kSurfaceWetness = R"(
uniform float uWetOn;
uniform float uWetness;
uniform float uPuddleAmount;

const float WATER_EDGE = 0.06;            // Of a relief's height, how far water takes to cover the ground
const float PUDDLE_SHORE = 0.05;          // Of standing water, how far before a puddle it rises through a relief
const float SHORE_DAMP = 16.0;            // How far above the water its banks stay damp
const float SHORE_FLOOD = 5.0;            // In rain, how far above it the water stands in pools along the edge
const float SHORE_REACH = 70.0;           // ...and how far from it across the ground
const float SHORE_NOISE = 3.0;            // How far the shore's edge wanders up and down

// How much water stands on the ground here, fixed in the world: broad pools with finer patches through them
float StandingWater(vec2 xz) {
    vec2 p = xz / 320.0;
    float broad = ValueNoise(p) * 0.6 + ValueNoise(p * 2.3 + 17.0) * 0.3 + ValueNoise(p * 5.1 + 3.0) * 0.1;
    return broad * 0.8 + ValueNoise(xz / 45.0 + 9.0) * 0.2;
}

// How far under water standing at `level` the ground is, both as heights within the surface's relief, eased in
// over the water's edge
float Submerged(float level, float ground) {
    return clamp((level - ground) / WATER_EDGE, 0.0, 1.0);
}

// Rain soaks surfaces open to the sky. Where water stands on the ground it reflects: a thin, uneven film around the
// edges and rippling puddles in the deepest spots, which with a normal map's heights are its low points. Fewer
// puddles shrink both into scattered patches. Along the water's edge it pools as the ground nears the water.
Wetness RainWetness(vec3 pos, vec3 n, vec2 relief, float shoreHeight, float noise) {
    float ground = 1.0 - relief.x; // From 0 at its deepest to 1 at its top or without one
    float gapLine = relief.y;      // The height its gaps lie under
    // Rain is tested from well above the surface, so people and other low things don't leave dry spots under them;
    // roofs and awnings are higher. Covered ground still stays half damp from splashes.
    float exposure =
        uRainMapValid > 0.5 ? SkyVisibility(0, pos + n * 6.0 + vec3(0.0, 150.0, 0.0), 2.5, noise) : 1.0;
    Wetness w = Dry();
    w.wet = uWetness * mix(0.5, 1.0, exposure) * mix(0.25, 1.0, smoothstep(-0.2, 0.9, n.y));
    // Water only stands on ground that is close to level
    if (n.y > 0.6) {
        float flood = 1.0 - smoothstep(0.0, SHORE_FLOOD, shoreHeight);
        float water = max(StandingWater(pos.xz), flood);
        float puddleStart = mix(0.85, 0.45, uPuddleAmount);
        float filmStart = puddleStart - mix(0.06, 0.22, uPuddleAmount);
        float soak = exposure * smoothstep(0.4, 1.0, uWetness);
        // A normal map's gaps fill first, soon after rain starts, and dry last. Like puddles, they hold more water
        // where it stands: just their deepest spots away from it, filling as puddles near, until along a puddle's
        // shore the water rises out of them and over the top of the relief where the puddle is.
        float shoreStart = puddleStart - PUDDLE_SHORE;
        // Finer patches break the gaps' water up, so some stretches away from puddles hold a little too
        float gapWater = water + (ValueNoise(pos.xz / 24.0 + 31.0) - 0.5) * 0.12;
        float gapFill = smoothstep(shoreStart - mix(0.06, 0.18, uPuddleAmount), shoreStart, gapWater);
        float gaps = gapLine * gapFill * exposure * smoothstep(0.2, 0.6, uWetness) * smoothstep(0.75, 0.95, n.y);
        float pool = smoothstep(shoreStart, puddleStart, water) +
                     WATER_EDGE * smoothstep(puddleStart, puddleStart + 0.04, water);
        w.puddle = max(Submerged(pool, ground) * smoothstep(0.96, 0.995, n.y) * soak, Submerged(gaps, ground));
        w.film = smoothstep(filmStart, puddleStart, water) * smoothstep(0.6, 0.95, n.y) * soak;
    }
    return w;
}

// How far across the ground from pos open water starts, SHORE_REACH if none is that near. Water boxes run on under the
// land, so standing just over one's surface doesn't make a shore: the ground has to dip SHORE_DIP below it, as some of
// it lies level with it. Heights here are told from there.
float ShoreDistance(vec3 pos, float surfaceY) {
    if (uTerrainOn < 0.5) {
        return 0.0;
    }
    const int DIRECTIONS = 8;
    const int STEPS = 3;
    float bed = surfaceY - SHORE_DIP;
    float here = max(pos.y - bed, 0.0);
    float best = SHORE_REACH;
    for (int i = 0; i < DIRECTIONS; i++) {
        float angle = (float(i) + 0.5) * 2.0 * PI / float(DIRECTIONS);
        vec2 dir = vec2(cos(angle), sin(angle));
        float before = here;
        for (int j = 1; j <= STEPS; j++) {
            float height = TerrainAt(pos.xz + dir * SHORE_REACH * float(j) / float(STEPS)).y - bed;
            if (height < 0.0) {
                // Between the two steps, where the ground dips
                float crossing = float(j - 1) + before / max(before - height, 1e-3);
                best = min(best, crossing * SHORE_REACH / float(STEPS));
                break;
            }
            before = height;
        }
    }
    return best;
}

// The height over the water that tells how wet a point is: it dries as fast with distance from open water as with
// height over it
float ShoreHeight(vec3 pos, float waterHeight, float surfaceY) {
    if (waterHeight > SHORE_DAMP + SHORE_NOISE) {
        return waterHeight;
    }
    return max(waterHeight, 0.0) + ShoreDistance(pos, surfaceY) * (SHORE_DAMP + SHORE_NOISE) / SHORE_REACH;
}

// What lies under water is soaked through, and the water's banks stay damp a little way up, in any weather. Rain adds
// its own, and so does what a waterfall's spray reaches, with a film of water on the ground beside it. under is how far
// beneath the water's level the surface lies, up to 1 for wholly: ground level with the water, which rounding puts over
// or under it from one view to the next, eases from one to the other.
Wetness WetnessAt(sampler2D depthTex, ivec2 p, vec4 pos, out float under) {
    float surfaceY;
    float waterHeight = WaterHeightAt(pos.xyz, surfaceY);
    under = clamp(-waterHeight / SHORE_DIP, 0.0, 1.0);
    if (under >= 1.0) {
        return Wetness(1.0, 0.0, 0.0);
    }
    FallSpray spray = FallSprayAt(pos.xyz);
    if (uWetness <= 0.0 && spray.damp <= 0.0 && waterHeight >= SHORE_DAMP + SHORE_NOISE) {
        return Dry();
    }
    // An uneven edge, so the damp doesn't end in a level line
    float shoreHeight = ShoreHeight(pos.xyz, waterHeight, surfaceY);
    shoreHeight += (ValueNoise(pos.xz / 40.0 + 57.0) * 2.0 - 1.0) * SHORE_NOISE;
    // Only what lies level holds the rain, or a film of spray
    vec3 n = uWetness > 0.0 || spray.film > 0.0 ? ReconstructNormal(depthTex, p, pos) : vec3(0.0, 1.0, 0.0);
    Wetness w = uWetness > 0.0 ? RainWetness(pos.xyz, n, ReliefAt(p), shoreHeight, FrameNoise(gl_FragCoord.xy)) : Dry();
    w.wet = max(max(w.wet, spray.damp), max(1.0 - smoothstep(0.0, SHORE_DAMP, shoreHeight), under));
    w.film = max(w.film, spray.film * smoothstep(0.6, 0.95, n.y)) * (1.0 - under);
    w.puddle *= 1.0 - under;
    return w;
}
)";

} // namespace Fast::PostFxShaders
