#pragma once

// GLSL for the water surfaces post-fx draws in place of the game's. The surface lies where the game's
// own does, and one set of waves, from swells down to ripples, tilts and shades it. The water takes its color from the
// game's, absorbing the light through it with depth, and shows the ground beneath (lit by caustics in the opaque
// stage), bent by the waves, and the scene and sky in reflection. From the water beneath, the world above shows through
// a circle overhead, and past it the surface mirrors the water.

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
out vec3 vTint;
out vec2 vGameUv0;
out vec2 vGameUv1;
out vec4 vShade;
flat out float vLod;

// The game's color for its water, averaged over its textures. They scroll over each other, so the second is read across
// the first rather than in step with it.
vec3 WaterTint() {
    vec3 sum = vec3(0.0);
    for (int y = 0; y < TINT_SAMPLES; y++) {
        for (int x = 0; x < TINT_SAMPLES; x++) {
            vec2 uv = (vec2(x, y) + 0.5) / float(TINT_SAMPLES);
            vec4 t0 = textureLod(uWaterTex0, uv, 0.0);
            vec4 t1 = textureLod(uWaterTex1, fract(uv.yx + 0.5 / float(TINT_SAMPLES)), 0.0);
            sum += Combine(t0, t1, aShade, aLod).rgb;
        }
    }
    return sum / float(TINT_SAMPLES * TINT_SAMPLES);
}

// A program for the surfaces seen from above and one for those seen from below each draw their own side's triangles
void main() {
    vWorld = aPos;
#ifdef FROM_BELOW
    vTint = vec3(0.0);
#else
    vTint = WaterTint();
#endif
    vGameUv0 = aUv;
    vGameUv1 = aUv1;
    vShade = aShade;
    vLod = aLod;
    vec4 clip = uViewProj * vec4(vWorld, 1.0);
    // Into the share of the depth range the game's own shader draws into
    gl_Position = vec4(clip.xy, clip.z * DEPTH_SCALE, clip.w);
}
)";

// What the surface reads from kWaterVs, ahead of kWaterFs and what may come between them
static const char* kWaterVaryings = R"(
in vec3 vWorld;
in vec3 vTint;
in vec2 vGameUv0;
in vec2 vGameUv1;
in vec4 vShade;
flat in float vLod;
)";

// What makes water look like water, read by its surface and by the falls
static const char* kWaterOptics = R"(
uniform float uReflectivity;
uniform float uMaxOpacity; // The most the water's color hides what lies beneath, however deep

const float WATER_STAIN = 0.35; // Of how much the water's color covers what's behind it, how much it colors that

// Water that runs white, in falls and rapids: the game colors it by its foam alone
const vec3 WATER_BODY = vec3(0.24, 0.4, 0.44); // Of the foam's color, what the clear water in rapids scatters back
const float SPARKLE = 0.35;                    // The sun on its ripples too fine to see

// How much of what lies behind this much water its color hides
float WaterOpacity(float through, float clarity) {
    return uMaxOpacity * (1.0 - exp(-through / clarity));
}

// A water color in proportion, clear in its strongest channel, which light through it takes on
vec3 FilterOf(vec3 color) {
    return clamp(color / max(Peak(color), 1e-3), 0.05, 1.0);
}

// What lies behind the water, stained by it
vec3 Stained(vec3 behind, vec3 color, float cover) {
    return behind * pow(FilterOf(color), vec3(WATER_STAIN * cover));
}

float WaterFresnel(vec3 dir, vec3 n) {
    return 0.02 + 0.98 * FresnelWeight(dot(-dir, n));
}

// How brightly ripples facing n glint with a light in direction l
float GlintToward(vec3 l, vec3 dir, vec3 n, float fresnel) {
    float nh = max(dot(n, normalize(l - dir)), 0.0);
    return pow(nh, 1200.0) * 4.0 * fresnel + pow(nh, 90.0) * 0.1;
}

vec3 SunGlint(vec3 dir, vec3 n, float fresnel, float sunVis) {
    if (uHasSun < 0.5 || uLightDir.y <= 0.0) {
        return vec3(0.0);
    }
    return uLightColor * GlintToward(uLightDir, dir, n, fresnel) * sunVis;
}

// The broad shine of the sun on running water
vec3 SunSparkle(vec3 dir, vec3 n, float sunVis) {
    float facing = max(dot(n, normalize(uLightDir - dir)), 0.0);
    return uHasSun > 0.5 ? uLightColor * pow(facing, 24.0) * SPARKLE * sunVis : vec3(0.0);
}
)";

static const char* kWaterFs = R"(
uniform sampler2DShadow uShadowMap;
uniform float uWaveAmp;      // World units the waves' normalized sum is scaled to
uniform float uWaveK;        // Radians per world unit of the longest wave
uniform float uShortestWave; // World units of the shortest wave shown in full, from Wave Detail
uniform float uCrest;        // World units the highest crest would rise above the water's rest
uniform float uGameTexture;  // How much of the game's own water texture shows over the surface
uniform float uFogOn;
uniform sampler2D uKept; // g: the caustics the lit opaque world left to the surface

// The waves: sharp-crested (the exponent of a sine), each shorter and lower than the one before. They tilt and shade
// the surface without moving it. WAVE_OCTAVES (kPostFxWaveOctaves) is defined by the backend.
// Each wave's direction, how many times the longest one's wavenumber it has, and how fast it runs in radians a second
uniform vec4 uWaveOctaves[WAVE_OCTAVES];

out vec4 fragColor;

vec3 WaterTint() {
#ifdef CHURN
    return uRapids > 0.0 ? vTint * WATER_BODY : vTint;
#else
    return vTint;
#endif
}

const float OCTAVE_WEIGHT = 0.8;
const float WAVE_NORM = 4.4631;  // The first ten waves' weights summed, which the height is divided by
const float WAVE_MEAN = 0.4658;  // exp(sin(x) - 1) averages this
const float WAVE_DRAG = 0.3;     // How far each wave pushes the shorter ones along it, gathering them on its crests
const float WAVE_PIXELS = 1.5;   // Waves shorter than this many pixels fade out, which would otherwise alias
const float SHORE_CALM = 40.0;   // Water this shallow, in world units, calms the waves

const int REFLECTION_STEPS = 48;
const float MIN_TRACED_REFLECTION = 0.05; // Fainter reflections show only the sky (tracing them: ~0.5 ms looking down)
const float SKY_DISTANCE = 100000.0;
const float REFLECT_BEND = 0.35;   // How far reflections follow the surface's tilt, so they waver instead of breaking up
const float REFRACT_PIXELS = 40.0;
const float REFRACT_DEPTH = 40.0;  // Water this deep bends the ground beneath fully

const float WAVE_SHADE = 0.8;      // How much slopes turned toward the light brighten the water, and away darken it
const float CREST_GLOW = 0.1;      // How much lighter the water turns toward the crests
const float CREST_LIGHT = 0.6;     // How much sun light passes through the crests toward a view facing it
const float FLOOR_SHOWN = 0.25;    // Of the ground beneath, how much must show through for caustics to show fully
const float VIEW_SLANT = 3.0;      // How far a typical view down onto the water travels through it per unit of depth

// Height above the water's rest at xz, in world units, and its slope along x and z. Each wave pushes the shorter ones
// along its slope, so how far each has been pushed is followed per unit of x and z (dq) for the slope to be exact.
// Waves too short to see at footprint, the world units across a pixel, or shorter than Wave Detail keeps, fade out, and
// with them every shorter one.
float WaveHeight(vec2 xz, float footprint, out vec2 slope) {
    vec2 q = xz * uWaveK;
    mat2 dq = mat2(uWaveK); // Column j: how q moves with xz[j]
    float pixel = max(footprint * WAVE_PIXELS, uShortestWave * 0.5) * uWaveK;
    float h = 0.0;
    vec2 dh = vec2(0.0);
    float w = 1.0;
    for (int i = 0; i < WAVE_OCTAVES; i++) {
        vec4 o = uWaveOctaves[i];
        float shown = clamp(2.0 * PI / (o.z * pixel) - 1.0, 0.0, 1.0);
        if (shown <= 0.0) {
            break;
        }
        float x = dot(o.xy, q) * o.z + uWaveTime * o.w + float(i) * 1.7;
        vec2 dx = (o.xy * dq) * o.z;
        float s = sin(x);
        float c = cos(x);
        float e = exp(s - 1.0);
        float push = w * WAVE_DRAG;
        q -= o.xy * (e * c * push);
        dq -= outerProduct(o.xy, dx * (e * (c * c - s) * push));
        h += (e - WAVE_MEAN) * w * shown;
        dh += dx * (e * c * w * shown);
        w *= OCTAVE_WEIGHT;
    }
    float scale = uWaveAmp / WAVE_NORM;
    slope = dh * scale;
    return h * scale;
}

// The surface's normal from every wave, and its height. Rain rings it.
vec3 WaveNormal(vec2 xz, float calm, float footprint, out float height) {
    vec2 slope;
    height = WaveHeight(xz, footprint, slope) * calm;
    slope *= calm;
    if (uRain > 0.0) {
        slope += RippleSlope(xz) * RIPPLE_SLOPE;
    }
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}

// The ray from the eye through a pixel, as far as the opaque world it meets, huge through the sky
ViewRay GroundRay(vec2 pix) {
    ivec2 q = ClampPixel(ivec2(pix));
    return RayThrough(vec2(q) + 0.5, texelFetch(uOpaqueDepth, q, 0).r);
}

float GroundDistance(vec2 pix) {
    return GroundRay(pix).dist;
}

// The world beneath the surface, bent by it where the water is deep enough
struct Beneath {
    vec3 color;
    float through; // How far through the water a typical view would reach it, from its depth
    ivec2 pixel;   // Where it shows on screen
    bool sky;
};

// How far the view travels through the water is taken from the depth where the view meets the ground, the same from
// every angle, so the water's edge holds still as the view turns. A view along the surface would otherwise see deep
// water where a view down onto it sees none. The depth is measured straight on: a bent view can land on nearer ground,
// which would show the water as shallow along the silhouettes of the waves.
Beneath SeenBeneath(vec3 n, float hitDist, float groundDist, float depth) {
    float straight = groundDist - hitDist;
    vec2 bent = gl_FragCoord.xy + n.xz * REFRACT_PIXELS * clamp(straight / REFRACT_DEPTH, 0.0, 1.0);
    // What stands in front of the water can't show through it
    ViewRay ray = GroundRay(bent);
    if (ray.dist - hitDist < 0.0) {
        bent = gl_FragCoord.xy;
        ray = GroundRay(bent);
    }
    ivec2 q = ClampPixel(ivec2(bent));
    Beneath b;
    b.color = texelFetch(uSceneColor, q, 0).rgb;
    b.through = max(depth, 0.0) * VIEW_SLANT;
    b.sky = groundDist >= NO_SURFACE;
    b.pixel = q;
    return b;
}

// Caustics on the ground beneath, which the lit opaque world left to the surface: as strong wherever enough of the
// ground shows through the water's color, so the water's depth doesn't dim them, fading as the water hides it
float CausticsSeen(Beneath b, float cover) {
    if (b.sky || uCausticsHanded < 0.5) {
        return 0.0;
    }
    return CausticFromKept(texelFetch(uKept, b.pixel, 0).g) * smoothstep(0.0, FLOOR_SHOWN, 1.0 - cover);
}

// How much of the ground the water's color hides: none at the shore, more the deeper it is, up to uMaxOpacity, so the
// bottom of a deep pool still shows. The same for all water, as the game's own opacity differs from one patch to the
// next. With no ground beneath there is nothing to show.
float WaterCover(Beneath b) {
    return b.sky ? 1.0 : WaterOpacity(b.through, uClarity);
}

vec3 WaterFilter() {
    return FilterOf(WaterTint());
}

// The sky in a direction: the game's own, where that direction is in reach and nothing stands in front of it, else an
// approximation of it
vec3 SkySeen(vec3 r) {
    vec3 fallback = SkyColor(r);
    vec4 sp = Project(uEye + r * SKY_DISTANCE);
    vec2 uv = (sp.xy - uViewport.xy) / uViewport.zw;
    if (sp.w <= 0.0 || !WithinReach(uv)) {
        return fallback;
    }
    ivec2 q = ClampPixel(ivec2(clamp(sp.xy, uViewport.xy, uViewport.xy + uViewport.zw - 1.0)));
    if (!IsSky(texelFetch(uOpaqueDepth, q, 0).r)) {
        return fallback;
    }
    return mix(fallback, texelFetch(uSceneColor, q, 0).rgb, ScreenEdgeFade(uv));
}

// The direction a view along dir leaves the surface in, mirrored about the waves tilted only REFLECT_BEND as far as they
// are, so the mirrored world wavers instead of breaking up, and always up into the world above
vec3 MirrorDirection(vec3 dir, vec3 n) {
    vec3 r = reflect(dir, normalize(vec3(n.x * REFLECT_BEND, 1.0, n.z * REFLECT_BEND)));
    r.y = abs(r.y);
    return r;
}

// The scene and sky in the surface, mixed in by amount
vec3 Reflection(vec3 hitPos, vec3 dir, vec3 n, float amount) {
    vec3 r = MirrorDirection(dir, n);
    if (amount < MIN_TRACED_REFLECTION) {
        return SkySeen(r);
    }
    float hit;
    vec3 traced = TraceReflection(hitPos + r * 2.0, r, REFLECTION_STEPS, 0.0, hitPos.y, hit);
    return mix(SkySeen(r), traced, hit);
}

// The water's own color, scattered back from within it: lighter on slopes turned toward the light and toward the crests,
// darker in the troughs, and lit through the crests by a sun ahead of the view. Without a sun the light falls from a
// fixed side. Darkness dims it as it does the surfaces around it, and local lights add to it.
vec3 WaterBody(vec3 n, float height, vec3 dir, float sunVis, vec3 localLight) {
    vec2 side = uHasSun > 0.5 && length(uLightDir.xz) > 0.01 ? normalize(uLightDir.xz) : vec2(0.6, 0.8);
    vec3 l = normalize(vec3(side.x, 0.8, side.y));
    float crest = height / max(uCrest, 1e-3);
    vec3 body = WaterTint() * DarknessKept() * max(1.0 + (dot(n, l) - l.y) * WAVE_SHADE + crest * CREST_GLOW, 0.2);
    if (uHasSun > 0.5 && uLightDir.y > 0.0 && length(dir.xz) > 1e-3) {
        float ahead = max(dot(normalize(dir.xz), side), 0.0);
        float through = ahead * ahead * ahead * clamp(crest, 0.0, 1.0) * sunVis;
        body += WaterFilter() * Peak(WaterTint()) * uLightColor * through * CREST_LIGHT;
    }
    return body + WaterTint() * localLight;
}

struct LocalLight {
    vec3 diffuse;
    vec3 glints;
};

// The local lights on the surface, as strong as on the ground around it (GatherLocalLight)
LocalLight LocalLightOn(vec3 pos, vec3 dir, vec3 n, float fresnel, float noise) {
    LocalLight local = LocalLight(vec3(0.0), vec3(0.0));
    mat2 rot = Rotation(noise * 2.0 * PI);
    for (int i = 0; i < uPointCount; i++) {
        vec3 toLight = uPointPos[i] - pos;
        float distSq = dot(toLight, toLight);
        float falloff = PointFalloff(i, distSq);
        vec3 l = toLight * inversesqrt(max(distSq, 1e-6));
        float nDotL = dot(n, l);
        if (falloff <= 0.0 || nDotL <= 0.0) {
            continue;
        }
        float visibility = uPointSlot[i] >= 0 ? SamplePointShadow(i, pos, vec3(0.0, 1.0, 0.0), rot) : 1.0;
        vec3 color = uPointColor[i] * uPointStrength;
        local.diffuse += color * PointBoost(falloff * nDotL * visibility);
        local.glints += color * PointBoost(falloff * visibility) * GlintToward(l, dir, n, fresnel);
    }
    return local;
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

#ifdef FROM_BELOW
uniform float uWindowIor; // How much the surface bends the view leaving the water, which sets how wide the circle is
const float SUN_THROUGH = 4.0; // How bright the sun shows through the surface from below
const float NATURAL_IOR = 1.33;
const float WINDOW_WAVER = 0.25; // How far a wave's tilt turns the view leaving the water, about as in nature
const float BELOW_SHADE = 6.0; // How much the mirrored water lightens on slopes turned toward the sun, and darkens away

// The water's own glow, mirrored by the surface: lighter and darker in ripples, as the waves turn toward the sun or away
vec3 MirroredGlow(vec3 dir, vec3 n) {
    vec3 mirrored = reflect(dir, -n);
    mirrored.y = -abs(mirrored.y);
    vec2 side = uHasSun > 0.5 && length(uLightDir.xz) > 0.01 ? normalize(uLightDir.xz) : vec2(0.6, 0.8);
    float shade = max(1.0 + dot(n.xz, side) * BELOW_SHADE, 0.3);
    return WaterGlow(mirrored, NO_SURFACE) * shade;
}

// The world above, seen through the surface along exitDir as the view leaves the water, with the sun where it lies along
// it. The world above was drawn before the water, so it is found on screen where the bent view would see it; where
// that lies off screen, or on what stands in front of the surface, the view is taken as straight.
vec3 SeenAbove(vec3 hitPos, vec3 exitDir, float hitDist, float groundDist, float sunVis) {
    float reach = groundDist >= NO_SURFACE ? SKY_DISTANCE : groundDist - hitDist;
    vec4 sp = Project(hitPos + exitDir * reach);
    vec2 uv = (sp.xy - uViewport.xy) / uViewport.zw;
    vec2 pix = gl_FragCoord.xy;
    if (sp.w > 0.0 && all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0))) &&
        GroundDistance(sp.xy) > hitDist) {
        pix = sp.xy;
    }
    ivec2 q = ClampPixel(ivec2(pix));
    vec3 seen = texelFetch(uSceneColor, q, 0).rgb;
    if (uHasSun > 0.5 && IsSky(texelFetch(uOpaqueDepth, q, 0).r)) {
        seen += uLightColor * pow(max(dot(exitDir, uLightDir), 0.0), 800.0) * SUN_THROUGH * sunVis;
    }
    return seen;
}

// The way the view leaves the water, bent by the surface as widely as the window asks, and by the waves as much as in
// nature whatever the window's width, so the world above wavers even where the surface hardly bends it
vec3 ExitDirection(vec3 dir, vec3 n) {
    vec3 exitDir = refract(dir, -n, uWindowIor);
    if (dot(exitDir, exitDir) < 1e-6) {
        return exitDir;
    }
    float waver = WINDOW_WAVER * clamp((NATURAL_IOR - uWindowIor) / (NATURAL_IOR - 1.0), 0.0, 1.0);
    return normalize(exitDir + vec3(n.x, 0.0, n.z) * waver);
}

// The surface seen from the water beneath it. In the circle overhead where the view still leaves the water, the world
// above shows through, bent by the waves; toward its edge, and past it, the surface mirrors the water, which glows with
// its own light. The water between the eye and the surface lies over it all.
void main() {
    vec3 toSurface = vWorld - uEye;
    float hitDist = length(toSurface);
    vec3 dir = toSurface / hitDist;
    float footprint = max(length(dFdx(vWorld.xz)), length(dFdy(vWorld.xz)));
    float height;
    vec3 n = WaveNormal(vWorld.xz, 1.0, footprint, height);
    vec3 color = MirroredGlow(dir, n);
    vec3 exitDir = ExitDirection(dir, n);
    if (dot(exitDir, exitDir) > 1e-6) {
        float mirror = 0.02 + 0.98 * FresnelWeight(dot(exitDir, n));
        float sunVis = uHasSun > 0.5 && uShadowsValid > 0.5
                           ? SampleShadow(uShadowMap, vWorld, vec3(0.0, 1.0, 0.0), FrameNoise(gl_FragCoord.xy))
                           : 1.0;
        vec3 above = SeenAbove(vWorld, exitDir, hitDist, GroundDistance(gl_FragCoord.xy), sunVis);
        color = mix(above, color, mirror);
    }
    color = ThroughWater(color, dir, hitDist);
    fragColor = vec4(uDebugView == DEBUG_WATER ? vec3(0.0, 0.0, 1.0) : color, 1.0);
}
#else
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
    // How deep the water is where the view meets the ground. Waves calm where the ground rises toward the surface.
    float depth = vWorld.y - (uEye.y + dir.y * min(groundDist, 1e5));
    float calm = smoothstep(0.0, SHORE_CALM, depth);
    float height;
    vec3 n = WaveNormal(hitPos.xz, calm, footprint, height);
#ifdef CHURN
    Churn churn = ChurnAt(hitPos.xz, footprint);
    Running running = Running(0.0, 0.0, vec2(0.0));
    if (churn.moved > 0.0) {
        running = PoolWater(hitPos.xz, churn, footprint);
        vec2 tilt = churn.rings + running.slope * FLOW_RIPPLES * churn.moved;
        n = normalize(vec3(n.x - tilt.x, n.y, n.z - tilt.y));
    }
#endif
    float sunVis = uHasSun > 0.5 && uShadowsValid > 0.5
                       ? SampleShadow(uShadowMap, hitPos, vec3(0.0, 1.0, 0.0), noise)
                       : 1.0;

    float fresnel = WaterFresnel(dir, n);
    LocalLight local = LocalLightOn(hitPos, dir, n, fresnel, noise);

    Beneath beneath = SeenBeneath(n, hitDist, groundDist, depth);
    float cover = WaterCover(beneath);
    float caustics = CausticsSeen(beneath, cover);
#ifdef CHURN
    cover *= 1.0 - churn.lip * LIP_CLEAR;
    caustics *= 1.0 - max(uRapids, churn.air); // Rough water focuses no light
#endif
    vec3 seen = Stained(beneath.color, WaterTint(), cover);
    vec3 color = mix(seen, WaterBody(n, height, dir, sunVis, local.diffuse), cover);
    color *= max(1.0 + caustics, 0.0);
    if (uGameTexture > 0.0) {
        vec4 game = GameTexture(PlaneUvHere(), hitPos.xz);
        color = mix(color, game.rgb * (DarknessKept() + local.diffuse), game.a * uGameTexture);
    }

    float wet = 1.0; // White water breaks up what the water mirrors
#ifdef CHURN
    if (running.white > 0.0) {
        color = AddWhite(color, running, n, SoftSun(uShadowMap, hitPos, 34.0, 4, noise), local.diffuse);
        wet = mix(1.0, WHITE_MIRROR, running.white);
    }
#endif
    float amount = clamp(uReflectivity * fresnel, 0.0, 1.0) * wet;
    if (amount > 0.0) {
        color = mix(color, Reflection(hitPos, dir, n, amount), amount);
    }
    color += local.glints * wet;
    if (uShadowsValid > 0.5) {
        color += SunGlint(dir, n, fresnel, sunVis) * wet;
#ifdef CHURN
        color += SunSparkle(dir, n, sunVis) * uRapids * wet;
#endif
    }

    if (uFogOn > 0.5) {
        color = mix(color, uFogColor, FogFactor(hitPos));
    }
    fragColor = vec4(uDebugView == DEBUG_WATER ? vec3(cover, amount, 0.0) : color, 1.0);
}
#endif
)";

// Specks drifting in the water the eye is in, catching its light: one in some of the cells of a grid around the eye
// that the water carries along, each drawn as a soft dot facing the eye, no smaller than about a pixel. SPECK_GRID is
// defined by the backend, which draws SPECK_GRID^3 instances.
static const char* kSpecksVs = R"(
uniform mat4 uViewProj;
uniform vec3 uEye;
uniform float uTime;
uniform float uSpecks;     // Share of the cells that hold one
uniform float uSurfaceY;   // The water's surface over the eye: none show above it
uniform vec2 uViewportSize;
out vec2 vCorner;
out float vDist;
out float vShine;

const float SPECK_CELL = 24.0;                 // World units between neighbouring cells
const float SPECK_RANGE = 240.0;               // How far from the eye they show
const float SPECK_NEAR = 20.0;                 // ...and within how far they fade out, too close to see
const float SPECK_RADIUS = 0.35;               // World units
const float SPECK_MIN_PIXELS = 0.7;            // Smaller ones grow to this radius and dim to match
const vec3 SPECK_DRIFT = vec3(2.0, 0.6, -1.4); // World units a second the water carries them

vec3 Hash33(vec3 p) {
    p = vec3(dot(p, vec3(127.1, 311.7, 74.7)), dot(p, vec3(269.5, 183.3, 246.1)), dot(p, vec3(113.5, 271.9, 124.6)));
    return fract(sin(p) * 43758.5453);
}

void main() {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    int id = gl_InstanceID;
    vec3 index = vec3(id % SPECK_GRID, (id / SPECK_GRID) % SPECK_GRID, id / (SPECK_GRID * SPECK_GRID));
    vec3 origin = (uEye - SPECK_DRIFT * uTime) / SPECK_CELL; // The eye in the drifting grid, in cells
    vec3 cell = floor(origin) + index - float(SPECK_GRID / 2);
    vec3 h = Hash33(cell);
    vec3 wobble = sin(uTime * (0.3 + h * 0.4) + h.zxy * 6.2832) * 0.08;
    vec3 rel = (cell + 0.2 + 0.6 * h.yzx + wobble - origin) * SPECK_CELL;
    vec3 world = uEye + rel;
    float dist = length(rel);
    if (h.x >= uSpecks || dist > SPECK_RANGE || dist < SPECK_NEAR * 0.25 || world.y > uSurfaceY) {
        return;
    }
    vec3 dir = rel / dist;
    vec3 right = normalize(cross(dir, abs(dir.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    vec3 up = cross(right, dir);
    // How many pixels its radius spans, from where its center and its edge land
    vec4 c0 = uViewProj * vec4(world, 1.0);
    vec4 c1 = uViewProj * vec4(world + up * SPECK_RADIUS, 1.0);
    if (c0.w <= 0.0) {
        return;
    }
    float pixels = length((c1.xy / c1.w - c0.xy / c0.w) * uViewportSize * 0.5);
    float grow = max(1.0, SPECK_MIN_PIXELS / max(pixels, 1e-4));
    // Corners at twice the radius, where the dot has faded out
    vec2 corner = vec2((gl_VertexID & 1) != 0 ? 1.0 : -1.0, (gl_VertexID & 2) != 0 ? 1.0 : -1.0);
    vCorner = corner;
    vDist = dist;
    float twinkle = 0.6 + 0.4 * sin(uTime * (1.5 + h.z * 2.0) + h.y * 6.2832);
    vShine = twinkle * smoothstep(SPECK_NEAR * 0.25, SPECK_NEAR, dist) / (grow * grow);
    vec3 pos = world + (right * corner.x + up * corner.y) * SPECK_RADIUS * grow * 2.0;
    gl_Position = uViewProj * vec4(pos, 1.0);
}
)";

static const char* kSpecksFs = R"(
in vec2 vCorner;
in float vDist;
in float vShine;
uniform sampler2D uFrontDepth;
uniform vec3 uSpeckLight; // The light in the water around them

out vec4 fragColor;

void main() {
    // Hidden by what stands nearer, and seen through the water in front of it
    ivec2 p = ClampPixel(ivec2(gl_FragCoord.xy));
    float sceneDist = RayThrough(gl_FragCoord.xy, texelFetch(uFrontDepth, p, 0).r).dist;
    float shown = vDist < sceneDist ? 1.0 : 0.0;
    float glow = exp(-4.0 * dot(vCorner, vCorner)) * vShine * shown;
    fragColor = vec4(uSpeckLight * exp(-WaterExtinction() * vDist) * glow, 0.0);
}
)";

} // namespace Fast::PostFxShaders
