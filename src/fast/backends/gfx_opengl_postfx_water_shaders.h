#pragma once

// GLSL for the water surfaces post-fx draws in place of the game's, seen from above. The surface lies where the game's
// own does, and one set of waves, from swells down to ripples, tilts and shades it. The water takes its color from the
// game's, absorbing the light through it with depth, and shows the ground beneath (lit by caustics in the opaque
// stage), bent by the waves, and the scene and sky in reflection.

namespace Fast::PostFxShaders {

// The game's color combiner for its water, run by both stages: the vertices average it over the textures for the
// water's color, and the surface can show the game's own texture over its own
static const char* kWaterCombiner = R"(
uniform sampler2D uWaterTex0;
uniform sampler2D uWaterTex1;
// The game's color combiner for this water: each cycle's a, b, c and d inputs, as CC_ codes
uniform ivec4 uCombColor[2];
uniform ivec4 uCombAlpha[2];
uniform int uTwoCycle;
uniform vec4 uPrim;
uniform vec4 uEnv;
uniform float uPrimLod;

// Combiner inputs, as the backend decodes the game's combine mode into them
const int CC_ONE = 1;
const int CC_COMBINED = 2;
const int CC_TEX0 = 3;
const int CC_TEX1 = 4;
const int CC_PRIM = 5;
const int CC_SHADE = 6;
const int CC_ENV = 7;
const int CC_COMBINED_A = 8;
const int CC_TEX0_A = 9;
const int CC_TEX1_A = 10;
const int CC_PRIM_A = 11;
const int CC_SHADE_A = 12;
const int CC_ENV_A = 13;
const int CC_LOD = 14;
const int CC_PRIM_LOD = 15;
const int CC_NOISE = 16;

const int TINT_SAMPLES = 8; // Along each side of the textures, for their average

// What a cycle of the combiner reads besides the colors set for the whole run
struct CombinerIn {
    vec4 combined;
    vec4 t0;
    vec4 t1;
    vec4 shade;
    float lod; // The triangle's LOD fraction
};

vec4 CombinerInput(int code, CombinerIn i) {
    if (code == CC_ONE) return vec4(1.0);
    if (code == CC_COMBINED) return i.combined;
    if (code == CC_TEX0) return i.t0;
    if (code == CC_TEX1) return i.t1;
    if (code == CC_PRIM) return uPrim;
    if (code == CC_SHADE) return i.shade;
    if (code == CC_ENV) return uEnv;
    if (code == CC_COMBINED_A) return vec4(i.combined.a);
    if (code == CC_TEX0_A) return vec4(i.t0.a);
    if (code == CC_TEX1_A) return vec4(i.t1.a);
    if (code == CC_PRIM_A) return vec4(uPrim.a);
    if (code == CC_SHADE_A) return vec4(i.shade.a);
    if (code == CC_ENV_A) return vec4(uEnv.a);
    if (code == CC_LOD) return vec4(i.lod);
    if (code == CC_PRIM_LOD) return vec4(uPrimLod);
    if (code == CC_NOISE) return vec4(0.5);
    return vec4(0.0);
}

// (a - b) * c + d, for color and alpha
vec4 CombineCycle(int cycle, CombinerIn i) {
    ivec4 c = uCombColor[cycle];
    ivec4 a = uCombAlpha[cycle];
    vec3 rgb = (CombinerInput(c.x, i).rgb - CombinerInput(c.y, i).rgb) * CombinerInput(c.z, i).rgb +
               CombinerInput(c.w, i).rgb;
    float alpha = (CombinerInput(a.x, i).a - CombinerInput(a.y, i).a) * CombinerInput(a.z, i).a +
                  CombinerInput(a.w, i).a;
    return vec4(rgb, alpha);
}

// The game's color for its water from its two textures' colors. The second cycle reads the textures the other way
// around, as on the N64.
vec4 Combine(vec4 t0, vec4 t1, vec4 shade, float lod) {
    vec4 c = CombineCycle(0, CombinerIn(vec4(0.0), t0, t1, shade, lod));
    if (uTwoCycle != 0) {
        c = CombineCycle(1, CombinerIn(c, t1, t0, shade, lod));
    }
    return clamp(c, 0.0, 1.0);
}
)";

// The game's water triangles where the game would draw them. Each vertex also carries the game's color for the water,
// averaged over its textures.
static const char* kWaterVs = R"(
in vec3 aPos;
in vec2 aUv;
in vec2 aUv1;
in vec4 aShade;
in float aLod;
uniform mat4 uViewProj;
out vec3 vWorld;
out vec4 vTint;
out vec2 vGameUv0;
out vec2 vGameUv1;
out vec4 vShade;
flat out float vLod;

// The game's color for its water, and how much it covers what lies beneath, averaged over its textures. They scroll
// over each other, so the second is read across the first rather than in step with it.
vec4 WaterTint() {
    vec4 sum = vec4(0.0);
    for (int y = 0; y < TINT_SAMPLES; y++) {
        for (int x = 0; x < TINT_SAMPLES; x++) {
            vec2 uv = (vec2(x, y) + 0.5) / float(TINT_SAMPLES);
            vec4 t0 = textureLod(uWaterTex0, uv, 0.0);
            vec4 t1 = textureLod(uWaterTex1, fract(uv.yx + 0.5 / float(TINT_SAMPLES)), 0.0);
            sum += Combine(t0, t1, aShade, aLod);
        }
    }
    return sum / float(TINT_SAMPLES * TINT_SAMPLES);
}

void main() {
    vWorld = aPos;
    vTint = WaterTint();
    vGameUv0 = aUv;
    vGameUv1 = aUv1;
    vShade = aShade;
    vLod = aLod;
    vec4 clip = uViewProj * vec4(vWorld, 1.0);
    // Into the share of the depth range the game's own shader draws into
    gl_Position = vec4(clip.xy, clip.z * DEPTH_SCALE, clip.w);
}
)";

static const char* kWaterFs = R"(
in vec3 vWorld;
in vec4 vTint;
in vec2 vGameUv0;
in vec2 vGameUv1;
in vec4 vShade;
flat in float vLod;

uniform sampler2DShadow uShadowMap;
uniform float uWaveAmp;     // World units the waves' normalized sum is scaled to
uniform float uWaveK;       // Radians per world unit of the longest wave
uniform float uCrest;       // World units the highest crest would rise above the water's rest
uniform float uGameTexture; // How much of the game's own water texture shows over the surface
uniform float uReflectivity;
uniform float uFogOn;

// The waves: sharp-crested (the exponent of a sine), each shorter and lower than the one before. They tilt and shade
// the surface without moving it.
const int WAVE_OCTAVES = 28; // kWaveOctaves in the backend
// Each wave's direction, how many times the longest one's wavenumber it has, and how fast it runs in radians a second
uniform vec4 uWaveOctaves[WAVE_OCTAVES];

out vec4 fragColor;

const float OCTAVE_WEIGHT = 0.8;
const float WAVE_NORM = 4.4631;  // The first ten waves' weights summed, which the height is divided by
const float WAVE_MEAN = 0.4658;  // exp(sin(x) - 1) averages this
const float WAVE_DRAG = 0.3;     // How far each wave pushes the shorter ones along it, gathering them on its crests
const float WAVE_PIXELS = 1.5;   // Waves shorter than this many pixels fade out, which would otherwise alias
const float SHORE_CALM = 40.0;   // Water this shallow, in world units, calms the waves

const int REFLECTION_STEPS = 48;
const float SKY_DISTANCE = 100000.0;
const float REFLECT_BEND = 0.35;   // How far reflections follow the surface's tilt, so they waver instead of breaking up
const float REFRACT_PIXELS = 40.0;
const float REFRACT_DEPTH = 40.0;  // Water this deep bends the ground beneath fully

const float ABSORB_LENGTH = 1.5;   // Of the clarity, how far light travels through the water before taking on its color
const float BODY_SHADE = 0.75;     // Of the game's color for the water, what deep water scatters back
const float WAVE_SHADE = 3.0;      // How much slopes turned toward the light brighten the water, and away darken it
const float CREST_GLOW = 0.6;      // How much lighter the water turns toward the crests
const float CREST_LIGHT = 0.6;     // How much sun light passes through the crests toward a view facing it
const float FLOOR_SHOWN = 0.25;    // Of the ground beneath, how much must show through for caustics to show fully

// Height above the water's rest at xz, in world units, of the first count waves. Each pushes the shorter ones along its
// slope. Waves too short to see at footprint, the world units across a pixel, fade out, and with them every shorter
// one.
float WaveHeight(vec2 xz, int count, float footprint) {
    vec2 q = xz * uWaveK;
    float pixel = footprint * uWaveK * WAVE_PIXELS;
    float h = 0.0;
    float w = 1.0;
    for (int i = 0; i < count; i++) {
        vec4 o = uWaveOctaves[i];
        float shown = clamp(2.0 * PI / (o.z * pixel) - 1.0, 0.0, 1.0);
        if (shown <= 0.0) {
            break;
        }
        float x = dot(o.xy, q) * o.z + uWaveTime * o.w + float(i) * 1.7;
        float e = exp(sin(x) - 1.0);
        q -= o.xy * (e * cos(x) * w * WAVE_DRAG);
        h += (e - WAVE_MEAN) * w * shown;
        w *= OCTAVE_WEIGHT;
    }
    return h / WAVE_NORM * uWaveAmp;
}

// The surface's normal from every wave, and its height. Rain rings it.
vec3 WaveNormal(vec2 xz, float calm, float footprint, out float height) {
    float e = max(footprint * 0.5, 0.05);
    height = WaveHeight(xz, WAVE_OCTAVES, footprint) * calm;
    float hx = WaveHeight(xz + vec2(e, 0.0), WAVE_OCTAVES, footprint) * calm;
    float hz = WaveHeight(xz + vec2(0.0, e), WAVE_OCTAVES, footprint) * calm;
    vec2 slope = vec2(hx - height, hz - height) / e;
    if (uRain > 0.0) {
        slope += RippleSlope(xz) * RIPPLE_SLOPE;
    }
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}

// How far along a ray from the eye through a pixel the opaque world lies, huge through the sky
float GroundDistance(vec2 pix) {
    ivec2 q = ClampPixel(ivec2(pix));
    return RayThrough(vec2(q) + 0.5, texelFetch(uOpaqueDepth, q, 0).r).dist;
}

// The world beneath the surface, bent by it where the water is deep enough
struct Beneath {
    vec3 color;
    float through; // How far through the water the view reaches it
    vec3 ground;   // Where the bent view reaches it, unless it reaches the sky
    ivec2 pixel;   // Where it shows on screen
    bool sky;
};

// How far the view travels through the water is measured straight on: a bent view can land on nearer ground, which
// would show the water as shallow along the silhouettes of the waves.
Beneath SeenBeneath(vec3 n, float hitDist, float groundDist) {
    float straight = groundDist - hitDist;
    vec2 bent = gl_FragCoord.xy + n.xz * REFRACT_PIXELS * clamp(straight / REFRACT_DEPTH, 0.0, 1.0);
    // What stands in front of the water can't show through it
    if (GroundDistance(bent) - hitDist < 0.0) {
        bent = gl_FragCoord.xy;
    }
    ivec2 q = ClampPixel(ivec2(bent));
    ViewRay ray = RayThrough(vec2(q) + 0.5, texelFetch(uOpaqueDepth, q, 0).r);
    Beneath b;
    b.color = texelFetch(uSceneColor, q, 0).rgb;
    b.through = max(straight, 0.0);
    b.sky = groundDist >= NO_SURFACE;
    b.ground = uEye + ray.dir * min(ray.dist, 1e5);
    b.pixel = q;
    return b;
}

vec3 GroundAt(ivec2 q) {
    q = ClampPixel(q);
    ViewRay ray = RayThrough(vec2(q) + 0.5, texelFetch(uOpaqueDepth, q, 0).r);
    return uEye + ray.dir * min(ray.dist, 1e5);
}

// Of two steps from p to the ground beside it, the shorter, which stays on p's surface at an edge
vec3 GroundStep(vec3 p, ivec2 q, ivec2 side) {
    vec3 ahead = GroundAt(q + side) - p;
    vec3 behind = p - GroundAt(q - side);
    return dot(ahead, ahead) < dot(behind, behind) ? ahead : behind;
}

// The ground's normal at a pixel, from the depth around it, facing the eye
vec3 GroundNormal(vec3 p, ivec2 q) {
    vec3 n = cross(GroundStep(p, q, ivec2(0, 1)), GroundStep(p, q, ivec2(1, 0)));
    n = length(n) > 1e-6 ? normalize(n) : vec3(0.0, 1.0, 0.0);
    return dot(n, uEye - p) < 0.0 ? -n : n;
}

// Caustics on the ground beneath, as strong wherever enough of it shows through the water's color, so the water's
// depth doesn't dim them; they fade as the water hides the ground
float CausticsSeen(Beneath b, float cover, float noise) {
    if (b.sky || !CausticsOn() || uHasSun < 0.5) {
        return 0.0;
    }
    int i = WaterAbove(b.ground);
    if (i < 0) {
        return 0.0;
    }
    // The cheap parts first: most of the rest is skipped where they leave caustics too faint to see
    float shine = CausticReach(i, b.ground) * smoothstep(0.0, FLOOR_SHOWN, 1.0 - cover);
    if (shine < 0.01) {
        return 0.0;
    }
    vec3 n = GroundNormal(b.ground, b.pixel);
    shine *= CausticFacing(n);
    if (shine < 0.01) {
        return 0.0;
    }
    if (uShadowsValid > 0.5) {
        shine *= SampleShadow(uShadowMap, b.ground, n, noise);
    }
    return shine < 0.01 ? 0.0 : CausticPattern(i, b.ground) * shine;
}

// The water's color in proportion, clear in its strongest channel, which light through it takes on
vec3 WaterFilter() {
    return clamp(vTint.rgb / max(Peak(vTint.rgb), 1e-3), 0.05, 1.0);
}

// The sky in a direction: the game's own, where that direction is in view and nothing stands in front of it, else an
// approximation of it
vec3 SkySeen(vec3 r) {
    vec3 fallback = SkyColor(r);
    vec4 sp = Project(uEye + r * SKY_DISTANCE);
    vec2 uv = (sp.xy - uViewport.xy) / uViewport.zw;
    if (sp.w <= 0.0 || any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        return fallback;
    }
    ivec2 q = ClampPixel(ivec2(sp.xy));
    if (!IsSky(texelFetch(uOpaqueDepth, q, 0).r)) {
        return fallback;
    }
    vec2 edge = smoothstep(vec2(0.0), vec2(0.08), uv) * smoothstep(vec2(0.0), vec2(0.08), 1.0 - uv);
    return mix(fallback, texelFetch(uSceneColor, q, 0).rgb, edge.x * edge.y);
}

// The direction a view along dir leaves the surface in, mirrored about the waves tilted only REFLECT_BEND as far as they
// are, so the mirrored world wavers instead of breaking up, and always up into the world above
vec3 MirrorDirection(vec3 dir, vec3 n) {
    vec3 r = reflect(dir, normalize(vec3(n.x * REFLECT_BEND, 1.0, n.z * REFLECT_BEND)));
    r.y = abs(r.y);
    return r;
}

// The scene and sky in the surface
vec3 Reflection(vec3 hitPos, vec3 dir, vec3 n) {
    vec3 r = MirrorDirection(dir, n);
    float hit;
    vec3 traced = TraceReflection(hitPos + r * 2.0, r, REFLECTION_STEPS, 0.0, hitPos.y, hit);
    return mix(SkySeen(r), traced, hit);
}

// The water's own color, scattered back from within it: lighter on slopes turned toward the light and toward the crests,
// darker in the troughs, and lit through the crests by a sun ahead of the view. Without a sun the light falls from a
// fixed side.
vec3 WaterBody(vec3 n, float height, vec3 dir, float sunVis) {
    vec2 side = uHasSun > 0.5 && length(uLightDir.xz) > 0.01 ? normalize(uLightDir.xz) : vec2(0.6, 0.8);
    vec3 l = normalize(vec3(side.x, 0.8, side.y));
    float crest = height / max(uCrest, 1e-3);
    vec3 body = vTint.rgb * BODY_SHADE * max(1.0 + (dot(n, l) - l.y) * WAVE_SHADE + crest * CREST_GLOW, 0.2);
    if (uHasSun > 0.5 && uLightDir.y > 0.0 && length(dir.xz) > 1e-3) {
        float ahead = max(dot(normalize(dir.xz), side), 0.0);
        float through = ahead * ahead * ahead * clamp(crest, 0.0, 1.0) * sunVis;
        body += WaterFilter() * Peak(vTint.rgb) * uLightColor * through * CREST_LIGHT;
    }
    return body;
}

vec3 SunGlint(vec3 dir, vec3 n, float fresnel, float sunVis) {
    if (uHasSun < 0.5 || uShadowsValid < 0.5 || uLightDir.y <= 0.0) {
        return vec3(0.0);
    }
    vec3 h = normalize(uLightDir - dir);
    float nh = max(dot(n, h), 0.0);
    float spec = pow(nh, 1200.0) * 4.0 * fresnel + pow(nh, 90.0) * 0.1;
    return uLightColor * spec * sunVis;
}

// How each texture's coordinates on the drawn triangle change for each world unit across its plane, from how they
// change across this pixel
struct PlaneUv {
    mat2 perXz0;
    mat2 perXz1;
};

PlaneUv PlaneUvHere() {
    mat2 xz = mat2(dFdx(vWorld.xz), dFdy(vWorld.xz));
    PlaneUv m;
    m.perXz0 = mat2(0.0);
    m.perXz1 = mat2(0.0);
    if (abs(determinant(xz)) > 1e-6) {
        mat2 toXz = inverse(xz);
        m.perXz0 = mat2(dFdx(vGameUv0), dFdy(vGameUv0)) * toXz;
        m.perXz1 = mat2(dFdx(vGameUv1), dFdy(vGameUv1)) * toXz;
    }
    return m;
}

// The game's own water, as its texture would show where the view meets the waves: its color, and how much it covers
vec4 GameTexture(PlaneUv m, vec2 xz) {
    vec2 offset = xz - vWorld.xz;
    vec4 t0 = texture(uWaterTex0, vGameUv0 + m.perXz0 * offset);
    vec4 t1 = texture(uWaterTex1, vGameUv1 + m.perXz1 * offset);
    return Combine(t0, t1, vShade, vLod);
}

// The surface seen from above: the ground beneath through the water, the water's own color, the scene and sky in
// reflection, and the sun's glint
void main() {
    vec3 toSurface = vWorld - uEye;
    float hitDist = length(toSurface);
    vec3 dir = toSurface / hitDist;
    vec3 hitPos = vWorld;
    float noise = FrameNoise(gl_FragCoord.xy);
    // World units across this pixel where it meets the surface, the longer way
    float footprint = max(length(dFdx(vWorld.xz)), length(dFdy(vWorld.xz)));
    float groundDist = GroundDistance(gl_FragCoord.xy);
    // Waves calm where the ground behind the water rises toward its surface
    float groundY = uEye.y + dir.y * min(groundDist, 1e5);
    float calm = smoothstep(0.0, SHORE_CALM, vWorld.y - groundY);
    float height;
    vec3 n = WaveNormal(hitPos.xz, calm, footprint, height);
    float sunVis = uHasSun > 0.5 && uShadowsValid > 0.5
                       ? SampleShadow(uShadowMap, hitPos, vec3(0.0, 1.0, 0.0), noise)
                       : 1.0;

    Beneath beneath = SeenBeneath(n, hitDist, groundDist);
    vec3 seen = beneath.color * pow(WaterFilter(), vec3(beneath.through / (uClarity * ABSORB_LENGTH)));
    float cover = beneath.sky ? 1.0 : 1.0 - pow(1.0 - min(vTint.a, 0.95), beneath.through / uClarity);
    vec3 color = mix(seen, WaterBody(n, height, dir, sunVis), cover);
    color *= max(1.0 + CausticsSeen(beneath, cover, noise), 0.0);
    if (uGameTexture > 0.0) {
        vec4 game = GameTexture(PlaneUvHere(), hitPos.xz);
        color = mix(color, game.rgb, game.a * uGameTexture);
    }

    float fresnel = 0.02 + 0.98 * FresnelWeight(dot(-dir, n));
    float amount = clamp(uReflectivity * fresnel, 0.0, 1.0);
    if (amount > 0.0) {
        color = mix(color, Reflection(hitPos, dir, n), amount);
    }
    color += SunGlint(dir, n, fresnel, sunVis);

    if (uFogOn > 0.5) {
        color = mix(color, uFogColor, FogFactor(hitPos));
    }
    fragColor = vec4(uDebugView == DEBUG_WATER ? vec3(cover, amount, 0.0) : color, 1.0);
}
)";

} // namespace Fast::PostFxShaders
