#pragma once

// Built-in GLSL for the dust that floats indoors. See gfx_opengl_postfx_shaders.h for how programs are put together.

namespace Fast::PostFxShaders {

// Motes of dust around the eye: one in some of the cells of a grid that drifts with the room's air, each drawn as a
// soft dot facing the eye, no smaller than about a pixel. Each takes the light that reaches it, so they only show in
// the light of windows and near lamps, and sink out of sight in between. DUST_GRID is defined by the backend, which
// draws DUST_GRID^3 instances. Needs kNoise, kPreludeCore, kPreludeLights and kPreludeWindows.
static const char* kDustVs = R"(
uniform vec2 uJitter; // TAA's, which the dust is drawn too late for
uniform vec2 uViewportSize;
uniform float uDust;     // Share of the cells that hold a mote
uniform float uDustSize; // How large motes are, 1 as tuned
out vec2 vCorner;
out float vDist;
out vec3 vLight;

const float DUST_CELL = 26.0;               // World units between neighbouring cells
const vec2 DUST_FAR = vec2(270.0, 400.0);   // How far from the eye they start to fade out, and are gone
const vec2 DUST_NEAR = vec2(12.0, 40.0);    // ...and how near, too close to see
const vec2 DUST_RADIUS = vec2(0.12, 0.32);  // World units, from the smallest to the largest
const float DUST_MIN_PIXELS = 0.75;         // Smaller ones grow to this radius and dim to match
const vec3 DUST_DRIFT = vec3(1.1, -0.5, 0.7); // World units a second the air carries them all
const float DUST_WANDER = 9.0;              // World units each one strays from there on eddies of its own
const float DUST_LOCAL_LIGHT = 0.5;
const float DUST_WINDOW_LIGHT = 0.3;
const float MIN_DUST_LIGHT = 0.004;

vec3 DustHash(vec3 p) {
    p = vec3(dot(p, vec3(127.1, 311.7, 74.7)), dot(p, vec3(269.5, 183.3, 246.1)), dot(p, vec3(113.5, 271.9, 124.6)));
    return fract(sin(p) * 43758.5453);
}

// The daylight falling on a mote through the windows, past what stands in its way
vec3 WindowLightAt(vec3 pos, vec3 dir) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uWindowCount; i++) {
        float travel = WindowTravel(i, pos);
        vec3 uvz = WindowCoord(i, pos);
        if (travel <= 0.0 || uvz.z >= 1.0) {
            continue;
        }
        float open = WindowOpening(i, uvz.xy, travel) * WindowFade(uvz.z);
        if (open > 0.0) {
            open *= WindowTap(i, uvz.xy, uvz.z - WINDOW_BIAS / uWindowReach[i]);
            total += uWindowColor[i] * (open * ShaftPhase(dir, uWindowDir[i], 0.6));
        }
    }
    return total * DUST_WINDOW_LIGHT;
}

// The light of lamps, flames and fairies, falling off faster than it does on surfaces, as in the rest of the air
vec3 LocalLightAt(vec3 pos) {
    vec3 total = vec3(0.0);
    for (int i = 0; i < uPointCount; i++) {
        vec3 d = pos - uPointPos[i];
        float f = max(PointFalloff(i, dot(d, d)), 0.0);
        total += uPointColor[i] * f * f;
    }
    return total * (DUST_LOCAL_LIGHT * uPointStrength);
}

void main() {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    int id = gl_InstanceID;
    vec3 index = vec3(id % DUST_GRID, (id / DUST_GRID) % DUST_GRID, id / (DUST_GRID * DUST_GRID));
    vec3 origin = (uEye - DUST_DRIFT * uTime) / DUST_CELL; // The eye in the drifting grid, in cells
    vec3 cell = floor(origin) + index - float(DUST_GRID / 2);
    vec3 h = DustHash(cell);
    if (h.x >= uDust) {
        return;
    }
    vec3 h2 = DustHash(cell + 71.0);
    vec3 eddy = sin(uTime * (0.12 + 0.2 * h2) + h.zxy * 6.2832) + 0.4 * sin(uTime * (0.5 + 0.5 * h.yzx) + h2 * 6.2832);
    vec3 rel = (cell + h.yzx - origin) * DUST_CELL + eddy * (DUST_WANDER / 1.4);
    float dist = length(rel);
    if (dist > DUST_FAR.y || dist < DUST_NEAR.x) {
        return;
    }
    vec3 world = uEye + rel;
    vec3 dir = rel / dist;
    vec4 c0 = uViewProj * vec4(world, 1.0);
    if (c0.w <= 0.0 || any(greaterThan(abs(c0.xy), vec2(c0.w * 1.05)))) {
        return;
    }
    vec3 light = WindowLightAt(world, dir) + LocalLightAt(world);
    if (Peak(light) < MIN_DUST_LIGHT) {
        return;
    }

    vec3 right = normalize(cross(dir, abs(dir.y) > 0.99 ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0)));
    vec3 up = cross(right, dir);
    // Few are large
    float radius = mix(DUST_RADIUS.x, DUST_RADIUS.y, h2.x * h2.x) * uDustSize;
    // How many pixels its radius spans, from where its center and its edge land
    vec4 c1 = uViewProj * vec4(world + up * radius, 1.0);
    float pixels = length((c1.xy / c1.w - c0.xy / c0.w) * uViewportSize * 0.5);
    float grow = max(1.0, DUST_MIN_PIXELS / max(pixels, 1e-4));
    // It tumbles, and flashes now and then as a flat side faces the eye
    float tumble = 0.5 + 0.5 * sin(uTime * (0.7 + 1.3 * h2.y) + h2.z * 6.2832);
    float shine = 0.35 + 0.4 * tumble + 1.6 * pow(tumble, 12.0);
    shine *= smoothstep(DUST_NEAR.x, DUST_NEAR.y, dist) * (1.0 - smoothstep(DUST_FAR.x, DUST_FAR.y, dist));
    // Corners at twice the radius, where the dot has faded out
    vec2 corner = vec2((gl_VertexID & 1) != 0 ? 1.0 : -1.0, (gl_VertexID & 2) != 0 ? 1.0 : -1.0);
    vCorner = corner;
    vDist = dist;
    vLight = light * shine / grow;
    vec3 pos = world + (right * corner.x + up * corner.y) * radius * grow * 2.0;
    gl_Position = uViewProj * vec4(pos, 1.0);
    gl_Position.xy -= uJitter * gl_Position.w;
}
)";

// Needs kThroughAir
static const char* kDustFs = R"(
in vec2 vCorner;
in float vDist;
in vec3 vLight;
uniform sampler2D uFrontDepth;
uniform float uDustBrightness;

out vec4 fragColor;

void main() {
    // Hidden by what stands nearer, fading as it nears a surface behind it, and dimmed by the haze and mist before it
    ivec2 p = ClampPixel(ivec2(gl_FragCoord.xy));
    float sceneDist = RayThrough(gl_FragCoord.xy, texelFetch(uFrontDepth, p, 0).r).dist;
    float shown = smoothstep(0.0, 4.0, sceneDist - vDist) * ShownThroughAir(p / 2, vDist, sceneDist);
    fragColor = vec4(vLight * (exp(-4.0 * dot(vCorner, vCorner)) * shown * uDustBrightness), 0.0);
}
)";

} // namespace Fast::PostFxShaders
