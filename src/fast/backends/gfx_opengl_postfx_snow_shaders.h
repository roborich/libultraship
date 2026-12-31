#pragma once

// GLSL for falling snow: flakes in the air around the eye, blown along by the wind the plants and the ground cover
// move with

namespace Fast::PostFxShaders {

// One flake in some of the cells of three grids around the eye, each reaching farther than the last with its flakes
// farther apart, so that a few near ones fall in front of many far ones. The grids move with the falling snow and
// flakes are told apart by their cells, so they need no state. Needs kAirRead. SNOW_GRID, SNOW_LAYERS and
// SNOW_WAYS come from the backend.
static const char* kSnowVs = R"(
uniform mat4 uViewProj;
uniform sampler2DShadow uSkyMap; // The rain's half of it, the view straight down (kPreludeShadows)
uniform mat4 uSkyViewProj[2];
uniform float uRainMapValid;
uniform sampler2DShadow uSnowWayMap; // The views back up each way snow comes down (SnowWay), side by side
uniform mat4 uSnowWayViewProj[SNOW_WAYS];
uniform int uSnowWaysDrawn;
uniform vec2 uJitter;     // TAA's, which the snow is drawn too late for
uniform vec3 uEye;
uniform float uTime;
uniform vec2 uViewportSize;
uniform float uSnow;      // Share of the cells that hold a flake
uniform float uSnowSize;  // How large flakes are, 1 as tuned
uniform float uSnowFlurry; // How far flakes wander from their way down, 1 as tuned
uniform float uSnowGusts; // How far gusts carry them, relative to the air that bends the plants
uniform vec3 uSnowMoved;  // How far they have fallen and the steady wind has blown them, world units
uniform vec3 uSnowSpeed;  // ...and how fast they do, world units a second
out vec2 vCorner;
out float vDist;
out float vOpacity;
out float vShade;

const float SNOW_CELL[SNOW_LAYERS] = float[](11.0, 27.0, 66.0); // World units between neighbouring cells
const float SNOW_RADIUS[SNOW_LAYERS] = float[](0.55, 0.85, 1.5); // Of an average flake, world units
const float SNOW_PACE[SNOW_LAYERS] = float[](1.0, 0.85, 1.2);    // Layers fall at paces of their own
const float SNOW_CELLS_APART = 256.0; // Cells after which the flakes repeat, far past the grid, to keep the hash exact
const vec2 SNOW_NEAR = vec2(12.0, 45.0); // Flakes this near the eye fade out, too close to see
const float SNOW_MIN_PIXELS = 0.75;      // Smaller ones grow to this radius and fade to match
const float SNOW_EXPOSURE = 0.022;       // Seconds of its motion a flake smears over
const vec3 SNOW_WANDER = vec3(16.0, 7.0, 16.0); // How far a flake wanders by itself, back and forth, world units
const vec3 SNOW_EDDY = vec3(20.0, 5.0, 20.0);   // ...and along with the flakes around it
const float SNOW_EDDY_TURN = 0.03; // Radians an eddy turns for each world unit across it
const float SNOW_SHELTER_EDGE = 4.0;     // Texels of the maps over which snow thins out under a roof's edge
const float SNOW_SHELTER_BIAS = 0.0004;

vec3 SnowHash(vec3 p) {
    p = vec3(dot(p, vec3(127.1, 311.7, 74.7)), dot(p, vec3(269.5, 183.3, 246.1)), dot(p, vec3(113.5, 271.9, 124.6)));
    return fract(sin(p) * 43758.5453);
}

// How far the flake at a place in the falling air has wandered from it, and how fast it does, world units a second
vec3 Flurry(vec3 place, vec3 h, out vec3 speed) {
    vec3 rate = mix(vec3(0.6), vec3(1.7), h);
    vec3 turn = uTime * rate + h.yzx * 6.2832;
    vec3 eddyRate = vec3(0.7, 0.9, 0.8);
    vec3 eddyTurn = uTime * eddyRate + (place.yzx + place.zxy) * SNOW_EDDY_TURN;
    speed = (cos(turn) * rate * SNOW_WANDER + cos(eddyTurn) * eddyRate * SNOW_EDDY) * uSnowFlurry;
    return (sin(turn) * SNOW_WANDER + sin(eddyTurn) * SNOW_EDDY) * uSnowFlurry;
}

// How open the way up is from a point in a view of a map that holds this many side by side: 1 with nothing in it, 0 under
// a roof or in a tunnel, and beyond: past the view's edges
float OpenAlong(sampler2DShadow map, int view, float views, mat4 viewProj, vec3 world, float beyond) {
    vec3 uvz = (viewProj * vec4(world, 1.0)).xyz * 0.5 + 0.5;
    vec2 reach = SNOW_SHELTER_EDGE * vec2(views, 1.0) / vec2(textureSize(map, 0));
    if (any(lessThan(uvz.xy, reach * 1.5)) || any(greaterThan(uvz.xy, 1.0 - reach * 1.5))) {
        return beyond;
    }
    float open = 0.0;
    for (int i = 0; i < 4; i++) {
        vec2 corner = vec2((i & 1) != 0 ? 1.0 : -1.0, (i & 2) != 0 ? 1.0 : -1.0);
        vec2 uv = uvz.xy + corner * reach;
        open += textureLod(map, vec3((uv.x + float(view)) / views, uv.y, uvz.z - SNOW_SHELTER_BIAS), 0.0) * 0.25;
    }
    return open;
}

float OpenWay(int way, vec3 world) {
    return way < uSnowWaysDrawn
               ? OpenAlong(uSnowWayMap, way, float(SNOW_WAYS), uSnowWayViewProj[way], world, 0.0)
               : 0.0;
}

// How much of the snow gets to a point: straight down, the way the steady wind blows it, or either of two ways that
// gusts bring this flake (which: 0 to 1). The higher a roof, the farther in under it more of those ways lead.
float SnowReaches(vec3 world, float which) {
    float open = uRainMapValid > 0.5 ? OpenAlong(uSkyMap, 0, 2.0, uSkyViewProj[0], world, 1.0) : 1.0;
    if (open < 1.0) {
        const int GUSTS = SNOW_WAYS - 1;
        int gust = min(int(which * float(GUSTS)), GUSTS - 1);
        open = max(open, OpenWay(0, world));
        open = max(open, OpenWay(1 + gust, world));
        open = max(open, OpenWay(1 + (gust + GUSTS / 2) % GUSTS, world));
    }
    return open;
}

vec2 OnScreen(vec4 clip) {
    return clip.xy / clip.w * uViewportSize * 0.5;
}

void main() {
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
    const int PER_LAYER = SNOW_GRID * SNOW_GRID * SNOW_GRID;
    int layer = gl_InstanceID / PER_LAYER;
    int id = gl_InstanceID % PER_LAYER;
    vec3 index = vec3(id % SNOW_GRID, (id / SNOW_GRID) % SNOW_GRID, id / (SNOW_GRID * SNOW_GRID));
    float size = SNOW_CELL[layer];
    vec3 origin = (uEye - uSnowMoved * SNOW_PACE[layer]) / size; // The eye in the moving grid, in cells
    vec3 cell = floor(origin) + index - float(SNOW_GRID / 2);
    vec3 known = mod(cell, SNOW_CELLS_APART) + float(layer) * 17.0;
    vec3 h = SnowHash(known);
    if (h.x >= uSnow) {
        return;
    }
    vec3 h2 = SnowHash(known.zxy + 31.7);
    vec3 place = cell + vec3(h.yz, h2.x);
    vec3 rel = (place - origin) * size;
    float gridDist = length(rel);
    vec3 flurrySpeed;
    rel += Flurry(place * size, h2, flurrySpeed);
    Air air = AirAt(uEye.xz + rel.xz);
    rel.xz += air.carried * uSnowGusts;
    float dist = length(rel);
    float reach = size * float(SNOW_GRID / 2 - 1);
    float farthest = max(dist, gridDist); // Gone by the grid's edge, however far it has wandered back in
    if (farthest >= reach || dist <= SNOW_NEAR.x) {
        return;
    }
    vec3 world = uEye + rel;
    vec4 center = uViewProj * vec4(world, 1.0);
    float open = center.w > 1.0 ? SnowReaches(world, SnowHash(known.yzx + 53.9).x) : 0.0;
    if (open <= 0.0) {
        return;
    }
    float radius = SNOW_RADIUS[layer] * mix(0.6, 1.5, h2.y * h2.y) * uSnowSize;

    // Facing the eye, drawn out along its motion across the view
    vec3 dir = rel / dist;
    vec3 speed = uSnowSpeed * SNOW_PACE[layer] + flurrySpeed +
                 vec3(air.bend.x, 0.0, air.bend.y) * (WIND_SPEED * uSnowGusts);
    vec3 across = speed - dir * dot(speed, dir);
    float smear = length(across);
    vec3 along = smear > 1e-3 ? across / smear : normalize(cross(dir, vec3(0.31, 0.2, 0.93)));
    vec3 side = cross(dir, along);
    float longer = 1.0 + smear * SNOW_EXPOSURE * 0.5 / radius;
    float pixels = length(OnScreen(uViewProj * vec4(world + side * radius, 1.0)) - OnScreen(center));
    float grow = max(1.0, SNOW_MIN_PIXELS / max(pixels, 1e-4));

    vec2 corner = vec2((gl_VertexID & 1) != 0 ? 1.0 : -1.0, (gl_VertexID & 2) != 0 ? 1.0 : -1.0);
    vec3 pos = world + (along * corner.x * max(longer, grow) + side * corner.y * grow) * radius;
    vCorner = corner;
    vDist = dist;
    vShade = mix(0.8, 1.1, h2.z);
    vOpacity = open * smoothstep(SNOW_NEAR.x, SNOW_NEAR.y, dist) * (1.0 - smoothstep(0.7, 1.0, farthest / reach)) /
               (grow * sqrt(longer));
    gl_Position = uViewProj * vec4(pos, 1.0);
    gl_Position.xy -= uJitter * gl_Position.w;
}
)";

// Needs kThroughAir
static const char* kSnowFs = R"(
in vec2 vCorner;
in float vDist;
in float vOpacity;
in float vShade;
uniform sampler2D uFrontDepth;
uniform float uFogOn; // The game's own fog

out vec4 fragColor;

const float SNOW_OPACITY = 0.9;
const float SNOW_SUN = 0.6;  // Share of the sun's light flakes scatter toward the eye
const float SNOW_SOFT = 6.0; // World units over which a flake fades out into what it falls behind

void main() {
    ivec2 p = ClampPixel(ivec2(gl_FragCoord.xy));
    ViewRay ray = RayThrough(gl_FragCoord.xy, texelFetch(uFrontDepth, p, 0).r);
    float shape = 1.0 - smoothstep(0.3, 1.0, length(vCorner));
    float alpha = shape * vOpacity * SNOW_OPACITY * clamp((ray.dist - vDist) / SNOW_SOFT, 0.0, 1.0);
    vec3 light = (uAmbientColor + (uHasSun > 0.5 ? uLightColor * SNOW_SUN : vec3(0.0))) * vShade;
    light = uFogOn > 0.5 ? mix(light, uFogColor, FogFactor(uEye + ray.dir * vDist)) : light;
    fragColor = vec4(ThroughAir(light, p / 2, vDist, ray.dist) * alpha, alpha);
}
)";

} // namespace Fast::PostFxShaders
