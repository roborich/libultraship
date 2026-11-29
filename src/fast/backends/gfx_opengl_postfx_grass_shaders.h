#pragma once

// GLSL for post-fx grass: a top-down map of the ground the world drew, and the blades grown from it

namespace Fast::PostFxShaders {

// The scene's grass floors from straight above, the highest where they overlap: where grass may grow, and at what
// height. Floors under water grow none.
static const char* kGrassFloorVs = R"(
in vec3 aPos;
uniform vec3 uMapCenter;
uniform float uMapHalfSize;
out vec3 vWorld;
void main() {
    vWorld = aPos;
    gl_Position = vec4((aPos.xz - uMapCenter.xz) / uMapHalfSize, 0.0, 1.0);
}
)";

static const char* kGrassFloorFs = R"(
in vec3 vWorld;
uniform vec3 uMapCenter;
uniform int uNumWater;
uniform vec4 uWaterRect[16];
uniform float uWaterY[16];
out vec4 oFloor;
void main() {
    for (int i = 0; i < uNumWater; i++) {
        vec4 r = uWaterRect[i];
        if (vWorld.y < uWaterY[i] && vWorld.x >= r.x && vWorld.x <= r.z && vWorld.z >= r.y && vWorld.z <= r.w) {
            discard;
        }
    }
    oFloor = vec4(vWorld.y - uMapCenter.y, 0.0, 0.0, 0.0);
}
)";

// The ground seen from straight above, around the camera, where it lies on a grass floor. Higher ground is nearer, so
// it hides what lies under it, but what stands well above the floor (a tree's branches, a bridge) is left out.
static const char* kGroundMapVs = R"(
in vec3 aPos;
in vec2 aUv;
in vec2 aClamp;
in vec3 aShade;
uniform vec3 uMapCenter;
uniform float uMapHalfSize;
uniform float uMapDepthRange;
out vec2 vUv0;
out vec2 vUv1;
out vec3 vShade;
out float vHeight;
void main() {
    vUv0 = aUv;
    vUv1 = aClamp;
    vShade = aShade;
    vHeight = aPos.y - uMapCenter.y;
    gl_Position = vec4((aPos.xz - uMapCenter.xz) / uMapHalfSize, -vHeight / uMapDepthRange, 1.0);
}
)";

// Color: the lit ground's color where it is grassy, weighted by how grassy (rgb), and how much of the texel this
// surface covers (a). Data: height (r), how grassy (g), coverage (a). Overlays blend over what is below them, so a
// dirt path drawn over a grass floor clears the grass under it.
static const char* kGroundMapFs = R"(
in vec2 vUv0;
in vec2 vUv1;
in vec3 vShade;
in float vHeight;
uniform sampler2D uGroundTex0;
uniform sampler2D uGroundTex1;
uniform float uHasTex1;
uniform float uShare;
uniform vec3 uTint;
uniform float uOverlay;
uniform sampler2D uGrassFloor;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oData;

// How far the drawn ground may lie from the grass floor under it, which the game's collision only roughly follows
const float FLOOR_MATCH = 30.0;

// On a floor the game calls grass, its green texels are the grass; dirt paths drawn over it lean red
float Grassiness(vec3 c) {
    return smoothstep(-0.005, 0.04, c.g - max(c.r, c.b));
}

void main() {
    if (abs(vHeight - texelFetch(uGrassFloor, ivec2(gl_FragCoord.xy), 0).r) > FLOOR_MATCH) {
        discard;
    }
    vec4 t0 = texture(uGroundTex0, vUv0);
    vec4 t1 = uHasTex1 > 0.5 ? texture(uGroundTex1, vUv1) : t0;
    vec3 albedo = mix(t0.rgb, t1.rgb, uShare) * uTint;
    float cover = uOverlay > 0.5 ? t0.a : 1.0;
    float grass = Grassiness(albedo) * cover;
    oColor = vec4(albedo * vShade * grass, cover);
    oData = vec4(vHeight, grass, 0.0, cover);
}
)";

// Clumps of blades on a grid of cells fixed in the world, generated from the vertex id: BLADES blades of 9 vertices
// each, joined into one triangle strip by repeating each blade's first and last vertex
static const char* kGrassVs = R"(
uniform mat4 uViewProj;
uniform vec3 uEye;
uniform float uTime;
uniform float uFogMul;
uniform float uFogOffset;
uniform sampler2D uGroundColor;
uniform sampler2D uGroundData;
uniform vec3 uMapCenter;
uniform float uMapHalfSize;
uniform vec2 uTiles[128]; // kGrassTilesPerDraw
uniform float uCell;
uniform int uTileCells;
uniform float uDensity;
uniform float uHeight;
uniform float uWidth;
uniform int uBlades;
uniform float uTaper;
uniform float uWind;
uniform float uReach;
uniform vec3 uPlayerPos;
out vec3 vColor;
out vec3 vNormal;
out float vFog;

const int BLADES = 8;
const int BLADE_VERTS = 9;
const int CLUMP_VERTS = BLADES * BLADE_VERTS;
// Instances are costly on their own, so each draws several clumps, joined into one strip like the blades
const int CLUMPS_PER_INSTANCE = 16;
const float GOLDEN_ANGLE = 2.39996;
const float NO_GROUND = -1000.0;

vec4 Hash4(vec2 p) {
    vec4 p4 = fract(vec4(p.xyxy) * vec4(0.1031, 0.1030, 0.0973, 0.1099));
    p4 += dot(p4, p4.wzxy + 33.33);
    return fract((p4.xxyz + p4.yzzw) * p4.zywx);
}

void Collapse() {
    gl_Position = vec4(0.0, 0.0, -2.0, 1.0);
    vColor = vec3(0.0);
    vNormal = vec3(0.0, 1.0, 0.0);
    vFog = 0.0;
}

// Ground height at a map texel, NO_GROUND where none was drawn
float HeightAt(ivec2 texel) {
    return texelFetch(uGroundData, texel, 0).r;
}

void main() {
    int clump = gl_InstanceID * CLUMPS_PER_INSTANCE + gl_VertexID / CLUMP_VERTS;
    int cellsPerTile = uTileCells * uTileCells;
    int cellIndex = clump % cellsPerTile;
    vec2 cellOrigin = uTiles[clump / cellsPerTile] + vec2(cellIndex % uTileCells, cellIndex / uTileCells) * uCell;
    vec2 cellKey = floor(cellOrigin / uCell + 0.5);
    vec4 clumpHash = Hash4(cellKey);
    vec2 root = cellOrigin + clumpHash.xy * uCell;

    // The ground under the clump
    ivec2 mapSize = textureSize(uGroundData, 0);
    vec2 mapUv = (root - uMapCenter.xz) / (2.0 * uMapHalfSize) + 0.5;
    ivec2 texel = ivec2(floor(mapUv * vec2(mapSize)));
    if (any(lessThan(texel, ivec2(1))) || any(greaterThanEqual(texel, mapSize - 1))) {
        Collapse();
        return;
    }
    vec4 data = texelFetch(uGroundData, texel, 0);
    float grass = data.g;
    float dist = distance(root, uEye.xz);
    float reachFade = 1.0 - smoothstep(uReach * 0.7, uReach, dist);
    if (data.r < NO_GROUND || clumpHash.z >= uDensity * smoothstep(0.3, 0.7, grass) || reachFade <= 0.0) {
        Collapse();
        return;
    }
    float texelWorld = 2.0 * uMapHalfSize / float(mapSize.x);
    float hl = HeightAt(texel - ivec2(1, 0)), hr = HeightAt(texel + ivec2(1, 0));
    float hd = HeightAt(texel - ivec2(0, 1)), hu = HeightAt(texel + ivec2(0, 1));
    // A neighbour off the ground (an edge) or far from it (a step) leaves that axis flat
    vec2 slope = vec2(hl > NO_GROUND && hr > NO_GROUND && abs(hr - hl) < 8.0 * texelWorld ? hr - hl : 0.0,
                      hd > NO_GROUND && hu > NO_GROUND && abs(hu - hd) < 8.0 * texelWorld ? hu - hd : 0.0);
    vec3 groundNormal = normalize(vec3(-slope.x, 2.0 * texelWorld, -slope.y));
    vec3 base = vec3(root.x, uMapCenter.y + data.r, root.y);
    // Weighted by how grassy, so dividing it out leaves the grass's own color
    vec3 groundColor = texelFetch(uGroundColor, texel, 0).rgb / max(grass, 1e-3);

    int clumpVertex = gl_VertexID % CLUMP_VERTS;
    int blade = clumpVertex / BLADE_VERTS;
    // Fewer blades further off
    float nearBlades = float(clamp(uBlades, 1, BLADES));
    int blades = int(mix(min(3.0, nearBlades), nearBlades, 1.0 - smoothstep(uReach * 0.25, uReach * 0.8, dist)) + 0.5);
    if (blade >= blades) {
        Collapse();
        return;
    }
    int k = clamp(clumpVertex % BLADE_VERTS - 1, 0, 6);
    float t = float(k / 2) / 3.0;
    float side = k == 6 ? 0.0 : float(k % 2) * 2.0 - 1.0;

    vec4 bladeHash = Hash4(cellKey * 1.37 + float(blade) * 17.13);
    float clumpScale = uHeight * (0.65 + 0.7 * clumpHash.w) * smoothstep(0.3, 0.8, grass) * reachFade;
    float len = clumpScale * (0.55 + 0.6 * bladeHash.x);
    float width = len * (0.09 + 0.06 * bladeHash.y) * uWidth;
    float angle = float(blade) * GOLDEN_ANGLE + clumpHash.x * 6.2832;
    vec3 outward = vec3(cos(angle), 0.0, sin(angle));
    float lean = 0.35 + 0.65 * bladeHash.z;
    float twist = (bladeHash.w - 0.5) * 1.6;
    vec3 across = normalize(vec3(-outward.z, 0.0, outward.x) * cos(twist) + vec3(0.0, sin(twist) * 0.3, 0.0));
    vec3 start = base + outward * clumpScale * 0.35 * sqrt(bladeHash.y);

    // Wind in slow gusts across the field, and a faster flutter
    vec2 windDir = normalize(vec2(1.0, 0.45));
    float gust = sin(dot(base.xz, windDir) * 0.012 - uTime * 1.3) * 0.6 + sin(dot(base.xz, vec2(-0.021, 0.017)) + uTime * 3.1) * 0.25;
    vec3 bend = outward * lean + vec3(windDir.x, 0.0, windDir.y) * gust * uWind;
    // Stepped-on blades lean away from the player
    vec2 away = base.xz - uPlayerPos.xz;
    float push = (1.0 - smoothstep(10.0, 40.0, length(away))) * step(abs(base.y - uPlayerPos.y), 40.0);
    bend += vec3(normalize(away + 1e-4).x, 0.0, normalize(away + 1e-4).y) * push * 1.2;

    float up = 1.0 - 0.45 * min(length(bend), 1.5) * t;
    vec3 pos = start + groundNormal * len * t * up + bend * len * t * t;
    // Broad at the base, narrowing to a point: the higher the taper, the sooner
    pos += across * side * width * (1.0 - pow(t, 2.0 / uTaper)) * 0.5;

    vec3 tangent = normalize(groundNormal * up + bend * 2.0 * t + 1e-4);
    vec3 normal = normalize(cross(across, tangent));
    // Leaves curve across their width. The post-fx lighting gives lit surfaces sun by their normal, so the blades take
    // mostly the ground's: thin blades turned to the sun would otherwise glint through shade.
    normal = normalize(normal + across * side * 0.35);
    vNormal = normalize(mix(normal * sign(dot(normal, uEye - pos) + 1e-4), groundNormal, 0.8));

    float shade = mix(0.78, 1.15, t) * (0.9 + 0.2 * bladeHash.x);
    vec3 tipTint = mix(vec3(1.0), vec3(1.12, 1.06, 0.72), t * t * bladeHash.z);
    vColor = groundColor * shade * tipTint;

    vec4 clip = uViewProj * vec4(pos, 1.0);
    vFog = clamp((clip.z / clip.w * uFogMul + uFogOffset) / 255.0, 0.0, 1.0);
    gl_Position = clip;
}
)";

// Writes the G-buffer like the game's opaque surfaces: no material maps, and the blade's own normal, marked as grass
static const char* kGrassFs = R"(
in vec3 vColor;
in vec3 vNormal;
in float vFog;
uniform vec3 uFogColor;
uniform float uFogOn;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oNormal;
layout(location = 2) out vec4 oMaterial;
layout(location = 3) out vec4 oSurfaceNormal;
layout(location = 4) out vec4 oRelief;
void main() {
    vec3 color = mix(vColor, uFogColor, vFog * uFogOn);
    oColor = vec4(color, 1.0);
    oNormal = vec4(0.0);
    oMaterial = vec4(0.0);
    // Alpha 2/3 marks the normal as already facing the right way, which the lighting can't tell from depth on blades
    oSurfaceNormal = vec4(normalize(vNormal) * 0.5 + 0.5, 2.0 / 3.0);
    oRelief = vec4(0.0);
}
)";

} // namespace Fast::PostFxShaders
