#pragma once

// GLSL for post-fx grass: a top-down map of the ground the world drew, and the blades grown from it

namespace Fast::PostFxShaders {

// The scene's floors from straight above, the highest where they overlap: where grass may grow, and at what height.
// Grass floors' heights (r), every floor's (g). Floors under water grow none.
static const char* kFloorVs = R"(
in vec4 aPos; // xyz, then 1 on a grass floor
uniform vec3 uMapCenter;
uniform float uMapHalfSize;
out vec3 vWorld;
out float vGrass;
void main() {
    vWorld = aPos.xyz;
    vGrass = aPos.w;
    gl_Position = vec4((aPos.xz - uMapCenter.xz) / uMapHalfSize, 0.0, 1.0);
}
)";

static const char* kFloorFs = R"(
in vec3 vWorld;
in float vGrass;
uniform vec3 uMapCenter;
uniform float uNoFloor;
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
    float height = vWorld.y - uMapCenter.y;
    oFloor = vec4(vGrass > 0.5 ? height : uNoFloor, height, 0.0, 0.0);
}
)";

// Reading growth maps, shared by the ground map and the plants that read growth maps themselves. A texel holds two
// plants, each an amount and a kind: red and green, blue and alpha.
static const char* kGrowthCodes = R"(
// The kind codes a growth map gives plants: lawn takes the ground's color, town grass and moss have tones of their own
const int KIND_LAWN = 0;
const int KIND_TOWN_GRASS = 1;
const int KIND_MOSS = MOSS_KIND;
// Poorer ground grows plants a little smaller, by up to this much
const float POOR_GROUND_SHRINK = 0.3;

ivec2 TexelKinds(vec4 texel) {
    return ivec2(texel.ga * 255.0 + 0.5);
}

// Each of a texel's plants' amounts, where it is of the kind
vec2 KindAmounts(vec4 texel, int kind) {
    ivec2 kinds = TexelKinds(texel);
    return vec2(kinds.x == kind ? texel.r : 0.0, kinds.y == kind ? texel.b : 0.0);
}

// Two plants' amounts together
float CombinedAmount(vec2 amounts) {
    return 1.0 - (1.0 - amounts.x) * (1.0 - amounts.y);
}

// How large plants grow on ground with this amount
float Fullness(float amount) {
    float poorness = 1.0 - amount;
    return 1.0 - POOR_GROUND_SHRINK * poorness * poorness;
}
)";

// The ground seen from straight above, around the camera, where it lies on a grass floor. Higher ground is nearer, so
// it hides what lies under it, but what stands well above the floor (a tree's branches, a bridge) is left out.
static const char* kGroundMapVs = R"(
in vec3 aPos;
in vec2 aUv;
in vec2 aUv1;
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
    vUv1 = aUv1;
    vShade = aShade;
    vHeight = aPos.y - uMapCenter.y;
    gl_Position = vec4((aPos.xz - uMapCenter.xz) / uMapHalfSize, -vHeight / uMapDepthRange, 1.0);
}
)";

// Color: the lit ground's color, weighted by how grassy (rgb), and how much of the texel this surface covers (a).
// Data: height (r), how grassy (g), the share of clumps a growth map grows (b), and on solid ground whether its
// growth map says where plants grow (a). Kinds: the shares of the plants that are town grass (r) and moss (g), and
// how much of the texel this surface covers (a). Overlays blend their color, g and b and kinds over what is below them,
// so a dirt path drawn over a grass floor clears the grass under it. Without a growth map, the ground must lie on a
// grass floor, and its green texels are the grass. With one, any floor will do and the map says where grass grows; the
// ground's color is weighted by how green it is, a little even where it isn't, so that bare ground's own color is kept
// and the green around it outweighs it. Town grass and moss have colors of their own, so theirs is only the ground's
// light. Some scenes grow moss instead of grass where there is no growth map (uUnmappedMoss).
static const char* kGroundMapFs = R"(
in vec2 vUv0;
in vec2 vUv1;
in vec3 vShade;
in float vHeight;
uniform sampler2D uGroundTex0;
uniform sampler2D uGroundTex1;
uniform sampler2D uGrowth0;
uniform sampler2D uGrowth1;
uniform float uHasTex1;
uniform vec2 uHasGrowth; // Texture 0's and 1's
uniform float uShare;
uniform vec3 uTint;
uniform float uOverlay;
uniform float uUnmappedMoss;
uniform sampler2D uFloors;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oData;
layout(location = 2) out vec4 oKinds;

// How far the drawn ground may lie from the floor under it, which the game's collision only roughly follows
const float FLOOR_MATCH = 30.0;

// On a floor the game calls grass, its green texels are the grass; dirt paths drawn over it lean red
float Grassiness(vec3 c) {
    return smoothstep(-0.005, 0.04, c.g - max(c.r, c.b));
}

// The plants' amount (x) and the shares of it that are town grass (y) and moss (z)
vec3 PlantGrowth(vec4 texel) {
    vec2 town = KindAmounts(texel, KIND_TOWN_GRASS);
    vec2 moss = KindAmounts(texel, KIND_MOSS);
    vec2 plants = KindAmounts(texel, KIND_LAWN) + town + moss;
    float total = plants.x + plants.y;
    vec2 shares = total > 0.0 ? vec2(town.x + town.y, moss.x + moss.y) / total : vec2(0.0);
    return vec3(CombinedAmount(plants), shares);
}

// Mixed as the textures are. A texture without a map takes the other's.
vec3 Growth() {
    vec3 g0 = uHasGrowth.x > 0.5 ? PlantGrowth(texture(uGrowth0, vUv0)) : vec3(0.0);
    vec3 g1 = uHasGrowth.y > 0.5 ? PlantGrowth(texture(uGrowth1, vUv1)) : vec3(0.0);
    if (uHasGrowth.x > 0.5 && uHasGrowth.y > 0.5) {
        return mix(g0, g1, uShare);
    }
    return uHasGrowth.x > 0.5 ? g0 : g1;
}

void main() {
    bool grows = uHasGrowth.x > 0.5 || uHasGrowth.y > 0.5;
    vec2 floors = texelFetch(uFloors, ivec2(gl_FragCoord.xy), 0).rg;
    if (abs(vHeight - (grows ? floors.g : floors.r)) > FLOOR_MATCH) {
        discard;
    }
    vec4 t0 = texture(uGroundTex0, vUv0);
    vec4 t1 = uHasTex1 > 0.5 ? texture(uGroundTex1, vUv1) : t0;
    vec3 albedo = mix(t0.rgb, t1.rgb, uShare) * uTint;
    bool overlay = uOverlay > 0.5;
    float cover = overlay ? t0.a : 1.0;
    vec3 growth = grows ? Growth() : vec3(0.0, 0.0, uUnmappedMoss);
    vec2 shares = growth.yz;
    float ownColors = shares.x + shares.y;
    float grass = Grassiness(albedo);
    float weight = (grows ? mix(mix(GROWTH_COLOR_FLOOR, 1.0, grass), 1.0, ownColors) : grass) * cover;
    // Plants with colors of their own keep only the light: the tint the textures are multiplied by, and the shade
    vec3 surface = mix(albedo, uTint, ownColors);
    oColor = vec4(surface * vShade * weight, cover);
    // An overlay's alpha is what it blends by; its own isn't kept
    oData = vec4(vHeight, weight, growth.x * cover, overlay ? cover : (grows ? 1.0 : 0.0));
    oKinds = vec4(shares * cover, 0.0, cover);
}
)";

// Plants are triangle strips generated from the vertex id: leaves (blades of grass, leaflets of moss) each a strip
// zigzagging up BLADE_ROWS rows to a point, joined into one strip by repeating each leaf's first and last vertex
// (BLADE_VERTS in all). BLADE_ROWS, BLADE_VERTS, TILES_PER_DRAW, NO_GROUND, THIN_REACH, THIN_GROWTH, FAR_BLADES and
// FEWER_BLADES come from the backend, as do MOSS_KIND (moss's code in growth maps) and MOSS_SIZE (how far a moss
// clump's leaflets reach out). Every plant's vertex shader starts with this: the view, the outputs the plants' fragment
// shader takes, and the leaves' shared shape.
static const char* kPlantVsBase = R"(
uniform mat4 uViewProj;
uniform vec3 uEye;
uniform float uFogMul;
uniform float uFogOffset;
uniform float uDensity;
uniform float uReach;
out vec3 vColor;
out vec3 vNormal;
out float vFog;

const int BLADE_POINTS = BLADE_VERTS - 2; // Without the repeated ends
const float GOLDEN_ANGLE = 2.39996;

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

// This vertex's row up its leaf (x, root to tip) and its side across it (y, 0 at the point)
vec2 LeafVertex() {
    int k = clamp(gl_VertexID % BLADE_VERTS - 1, 0, BLADE_POINTS - 1);
    return vec2(float(k / 2) / float(BLADE_ROWS), k == BLADE_POINTS - 1 ? 0.0 : float(k % 2) * 2.0 - 1.0);
}

// Leaves curve across their width. The post-fx lighting gives lit surfaces sun by their normal, so leaves take this
// much of the surface's they grow from: thin leaves turned to the sun would otherwise glint through shade.
vec3 LeafNormal(vec3 across, vec3 tangent, float side, vec3 pos, vec3 surfaceNormal, float surfaceShare) {
    vec3 normal = normalize(normalize(cross(across, tangent)) + across * side * 0.35);
    return normalize(mix(normal * sign(dot(normal, uEye - pos) + 1e-4), surfaceNormal, surfaceShare));
}

void Emit(vec3 pos, vec3 color, vec3 normal) {
    vColor = color;
    vNormal = normal;
    vec4 clip = uViewProj * vec4(pos, 1.0);
    vFog = clamp((clip.z / clip.w * uFogMul + uFogOffset) / 255.0, 0.0, 1.0);
    // Into the share of the depth range the game's own shader draws into
    gl_Position = vec4(clip.xy, clip.z * DEPTH_SCALE, clip.w);
}

// Plants thin out with distance. Level 0 grows out to the first share of the reach, level 1 to the second, level 2 to
// the reach itself. Each shrinks away over the last of its level's reach, and grows a little larger as each finer
// level shrinks away around it, to fill in for them.
float ThinScale(int level, float dist) {
    float scale = 1.0;
    for (int finer = 0; finer < level; finer++) {
        float reach = uReach * THIN_REACH[finer];
        scale += THIN_GROWTH * smoothstep(reach * 0.7, reach, dist);
    }
    float reach = uReach * THIN_REACH[level];
    return scale * (1.0 - smoothstep(reach * 0.7, reach, dist));
}
)";

// Plants on the ground map: on ground with a growth map, its amount is the share of clumps that grow. Clumps lie on a
// grid of cells fixed in the world, uClumpVerts / BLADE_VERTS leaves a clump and
// uInstanceClumps clumps an instance, over tiles of uTileCells by uTileCells cells, every uCellStride'th cell of the
// grid.
static const char* kGroundPlantsVs = R"(
uniform sampler2D uGroundColor;
uniform sampler2D uGroundData;
uniform sampler2D uGroundKinds;
uniform vec3 uMapCenter;
uniform float uMapHalfSize;
uniform vec2 uTiles[TILES_PER_DRAW];
uniform float uCell;
uniform int uTileCells;
uniform int uCellStride;
uniform int uClumpVerts;
uniform int uInstanceClumps;
uniform float uLargeKeep; // Drawing large clumps on their own grid: the share of its cells that grow one, else 0

// A neighbouring texel this many texels' width higher or lower is a step, which the ground's slope ignores
const float MAX_SLOPE_STEP = 8.0;
// Grass on such ground that isn't green itself takes the color of the green around it: map texels on rings this many
// texels out
const float NEAR_RINGS[2] = float[2](3.0, 7.0);
const int NEAR_RING_TAPS = 8;
// What a clump grows, by the shares of the ground map's kinds
const int PLANT_LAWN = 0;
const int PLANT_TOWN_GRASS = 1;
const int PLANT_MOSS = 2;

struct Clump {
    vec2 cellKey;
    vec4 hash;
    vec2 root;
    bool large; // Grows on its own, larger and fuller than the clumps around it
};

// The ground under a clump, as the ground map has it, and how it grows plants
struct Ground {
    ivec2 texel;
    vec4 data;
    vec4 kinds;
    bool mapped;    // A growth map says where plants grow on it
    float fill;     // How fully it grows them
    float chance;   // The share of clumps that grow
    float fullness; // How large they grow
};

// The clump's cell, from the tile it lies in, and where in the cell it roots. A cell is the same clump whichever
// stride draws it.
Clump ClumpAt(int index) {
    int cellsPerTile = uTileCells * uTileCells;
    int cellIndex = index % cellsPerTile;
    vec2 cell = vec2(cellIndex % uTileCells, cellIndex / uTileCells) * float(uCellStride);
    vec2 cellOrigin = uTiles[index / cellsPerTile] + cell * uCell;
    Clump c;
    c.cellKey = floor(cellOrigin / uCell + 0.5);
    c.hash = Hash4(c.cellKey);
    c.root = cellOrigin + c.hash.xy * uCell;
    c.large = uLargeKeep > 0.0 && Hash4(c.cellKey + 91.7).x < uLargeKeep;
    return c;
}

Clump ThisClump() {
    return ClumpAt(gl_InstanceID * uInstanceClumps + gl_VertexID / uClumpVerts);
}

int ThisLeaf() {
    return (gl_VertexID % uClumpVerts) / BLADE_VERTS;
}

// Every cell's clump grows out to the first share of the reach (level 0), every second cell's along each side to the
// second (level 1), and every fourth's to the reach itself (level 2), as do large clumps
int ClumpLevel(Clump clump) {
    ivec2 key = ivec2(clump.cellKey);
    if (clump.large || ((key.x & 3) == 0 && (key.y & 3) == 0)) {
        return 2;
    }
    return (key.x & 1) == 0 && (key.y & 1) == 0 ? 1 : 0;
}

// The map texel under a point, false off the map's edge (whose texels have no neighbours to slope by)
bool MapTexel(vec2 xz, out ivec2 texel) {
    ivec2 mapSize = textureSize(uGroundData, 0);
    texel = ivec2(floor(((xz - uMapCenter.xz) / (2.0 * uMapHalfSize) + 0.5) * vec2(mapSize)));
    return all(greaterThanEqual(texel, ivec2(1))) && all(lessThan(texel, mapSize - 1));
}

// Ground height at a map texel, under NO_GROUND where none was drawn
float HeightAt(ivec2 texel) {
    return texelFetch(uGroundData, texel, 0).r;
}

// False where there is no ground
bool GroundUnder(vec2 xz, out Ground g) {
    g.data = vec4(NO_GROUND - 1.0, 0.0, 0.0, 0.0);
    g.kinds = vec4(0.0);
    if (MapTexel(xz, g.texel)) {
        g.data = texelFetch(uGroundData, g.texel, 0);
        g.kinds = texelFetch(uGroundKinds, g.texel, 0);
    }
    float grass = g.data.g;
    float amount = g.data.b;
    g.mapped = g.data.a > 0.5 || amount > 0.0;
    g.fill = g.mapped ? amount : grass;
    g.chance = g.mapped ? amount : smoothstep(0.3, 0.7, grass);
    g.fullness = g.mapped ? Fullness(amount) : smoothstep(0.3, 0.8, grass);
    return g.data.r >= NO_GROUND;
}

// Each clump is one kind, rolled against the kinds' shares of the ground under it
int ClumpKind(Clump clump, Ground ground) {
    float roll = Hash4(clump.cellKey + 53.1).x;
    return roll < ground.kinds.g ? PLANT_MOSS : (roll < ground.kinds.g + ground.kinds.r ? PLANT_TOWN_GRASS : PLANT_LAWN);
}

vec3 GroundPoint(Clump clump, Ground ground) {
    return vec3(clump.root.x, uMapCenter.y + ground.data.r, clump.root.y);
}

// The ground around a texel, its colors weighted as the ground map weighs them and their weights summed: the green
// among it outweighs the rest
vec4 NearGround(ivec2 texel) {
    ivec2 last = textureSize(uGroundColor, 0) - 1;
    vec4 sum = vec4(0.0);
    for (int ring = 0; ring < 2; ring++) {
        for (int i = 0; i < NEAR_RING_TAPS; i++) {
            float angle = (float(i) + 0.5 * float(ring)) * 6.2832 / float(NEAR_RING_TAPS);
            ivec2 at = clamp(texel + ivec2(round(vec2(cos(angle), sin(angle)) * NEAR_RINGS[ring])), ivec2(0), last);
            sum += vec4(texelFetch(uGroundColor, at, 0).rgb, texelFetch(uGroundData, at, 0).g);
        }
    }
    return sum;
}

// The map's color under a clump, weighted as the ground map weighs it. Ground with a growth map that isn't green leans
// to the color of the green ground around it. Plants with colors of their own find only the ground's light here.
vec3 GroundColor(Ground ground) {
    float weight = ground.data.g;
    vec3 own = texelFetch(uGroundColor, ground.texel, 0).rgb / max(weight, 1e-3);
    float green = clamp((weight - GROWTH_COLOR_FLOOR) / (1.0 - GROWTH_COLOR_FLOOR), 0.0, 1.0);
    float ownShare = smoothstep(0.3, 0.8, green);
    if (!ground.mapped || ownShare >= 1.0) {
        return own;
    }
    vec4 near = NearGround(ground.texel);
    return mix(near.rgb / max(near.a, 1e-3), own, ownShare);
}

// Flat along an axis whose neighbour is off the ground (an edge) or far from it (a step)
vec3 GroundNormal(Ground ground) {
    ivec2 texel = ground.texel;
    float texelWorld = 2.0 * uMapHalfSize / float(textureSize(uGroundData, 0).x);
    float maxStep = MAX_SLOPE_STEP * texelWorld;
    float hl = HeightAt(texel - ivec2(1, 0)), hr = HeightAt(texel + ivec2(1, 0));
    float hd = HeightAt(texel - ivec2(0, 1)), hu = HeightAt(texel + ivec2(0, 1));
    vec2 slope = vec2(hl > NO_GROUND && hr > NO_GROUND && abs(hr - hl) < maxStep ? hr - hl : 0.0,
                      hd > NO_GROUND && hu > NO_GROUND && abs(hu - hd) < maxStep ? hu - hd : 0.0);
    return normalize(vec3(-slope.x, 2.0 * texelWorld, -slope.y));
}
)";

// Blades of grass in clumps
static const char* kGrassVsMain = R"(
uniform float uTime;
uniform float uHeight;
uniform float uWidth;
uniform int uBlades;
uniform float uTaper;
uniform float uSizeVariation;
uniform float uPatchSize;
uniform float uLargeSize;
uniform float uWind;
uniform vec3 uPlayerPos;

// The player pushes blades aside fully within the first distance, not at all past the second, and not when this far
// above or below them
const vec2 PUSH_RANGE = vec2(10.0, 40.0);
const float PUSH_HEIGHT = 40.0;
const float PUSH_STRENGTH = 1.2;
// How far a blade's tip leans out, as a share of its length: standing up, as a lawn does
const vec2 BLADE_LEAN = vec2(0.16, 0.45);
// Town grass's blades, half one tone and half the other, lit as the ground under them is
const vec3 TOWN_GRASS_TONES[2] = vec3[2](vec3(105.0, 129.0, 38.0) / 255.0, vec3(129.0, 137.0, 57.0) / 255.0);

// Smooth noise, 0 to 1: random values on a lattice of unit cells, blended across each cell
float ValueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = Hash4(i).x, b = Hash4(i + vec2(1.0, 0.0)).x;
    float c = Hash4(i + vec2(0.0, 1.0)).x, d = Hash4(i + vec2(1.0, 1.0)).x;
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// Patches of taller and shorter grass: broad noise with finer noise over it, around 1
float PatchScale(vec2 xz) {
    vec2 p = xz / uPatchSize;
    float n = ValueNoise(p) * 0.65 + ValueNoise(p * 2.7 + 17.0) * 0.35;
    return mix(1.0, 0.35 + 1.3 * n, uSizeVariation);
}

// Fewer blades further off. Large clumps grow all of theirs.
int BladeCount(float dist, bool large) {
    float nearBlades = large ? float(BLADES) : float(clamp(uBlades, 1, BLADES));
    float nearness = 1.0 - smoothstep(uReach * FEWER_BLADES.x, uReach * FEWER_BLADES.y, dist);
    return int(mix(min(FAR_BLADES, nearBlades), nearBlades, nearness) + 0.5);
}

// How far a blade's tip is carried off upright: its own lean, the wind in slow gusts across the field and a faster
// flutter, and the player pushing it aside
vec3 Bend(vec3 base, vec3 outward, float lean) {
    vec2 windDir = normalize(vec2(1.0, 0.45));
    float gust = sin(dot(base.xz, windDir) * 0.012 - uTime * 1.3) * 0.6 +
                 sin(dot(base.xz, vec2(-0.021, 0.017)) + uTime * 3.1) * 0.25;
    vec3 bend = outward * lean + vec3(windDir.x, 0.0, windDir.y) * gust * uWind;
    vec2 away = base.xz - uPlayerPos.xz;
    float push = (1.0 - smoothstep(PUSH_RANGE.x, PUSH_RANGE.y, length(away))) *
                 step(abs(base.y - uPlayerPos.y), PUSH_HEIGHT);
    vec2 awayDir = normalize(away + 1e-4);
    return bend + vec3(awayDir.x, 0.0, awayDir.y) * push * PUSH_STRENGTH;
}

void main() {
    Clump clump = ThisClump();
    int blade = ThisLeaf();
    float dist = distance(clump.root, uEye.xz);
    float reachFade = ThinScale(ClumpLevel(clump), dist);
    Ground ground;
    bool found = GroundUnder(clump.root, ground);
    int kind = ClumpKind(clump, ground);
    // Large clumps grow wherever the ground is grassy, however sparse the grass around them. The large clumps' own
    // grid grows nothing else. Moss draws in a pass of its own.
    bool grows = clump.large ? ground.fill >= 0.5 : uLargeKeep == 0.0 && clump.hash.z < uDensity * ground.chance;
    if (!found || !grows || kind == PLANT_MOSS || reachFade <= 0.0 || blade >= BladeCount(dist, clump.large)) {
        Collapse();
        return;
    }
    vec3 base = GroundPoint(clump, ground);
    vec3 groundNormal = GroundNormal(ground);
    // Weighted by how grassy, so dividing it out leaves the grass's own color, or town grass's light
    vec3 groundColor = GroundColor(ground);
    vec2 leaf = LeafVertex();
    float t = leaf.x, side = leaf.y;

    vec4 bladeHash = Hash4(clump.cellKey * 1.37 + float(blade) * 17.13);
    float clumpScale = uHeight * (0.65 + 0.7 * clump.hash.w) * PatchScale(clump.root) *
                       (clump.large ? uLargeSize : 1.0) * ground.fullness * reachFade;
    float len = clumpScale * (0.55 + 0.6 * bladeHash.x);
    float width = len * (0.09 + 0.06 * bladeHash.y) * uWidth;
    float angle = float(blade) * GOLDEN_ANGLE + clump.hash.x * 6.2832;
    vec3 outward = vec3(cos(angle), 0.0, sin(angle));
    float twist = (bladeHash.w - 0.5) * 1.6;
    vec3 across = normalize(vec3(-outward.z, 0.0, outward.x) * cos(twist) + vec3(0.0, sin(twist) * 0.3, 0.0));
    vec3 start = base + outward * clumpScale * 0.35 * sqrt(bladeHash.y);
    vec3 bend = Bend(base, outward, mix(BLADE_LEAN.x, BLADE_LEAN.y, bladeHash.z));

    float up = 1.0 - 0.45 * min(length(bend), 1.5) * t;
    vec3 pos = start + groundNormal * len * t * up + bend * len * t * t;
    // Broad at the base, narrowing to a point: the higher the taper, the sooner
    pos += across * side * width * (1.0 - pow(t, 2.0 / uTaper)) * 0.5;
    vec3 tangent = normalize(groundNormal * up + bend * 2.0 * t + 1e-4);

    float shade = mix(0.78, 1.15, t) * (0.9 + 0.2 * bladeHash.x);
    vec3 tipTint = mix(vec3(1.0), vec3(1.12, 1.06, 0.72), t * t * bladeHash.z);
    vec3 color = kind == PLANT_TOWN_GRASS ? groundColor * TOWN_GRASS_TONES[int(Hash4(bladeHash.xy * 31.7).x < 0.5)]
                                          : groundColor;
    Emit(pos, color * shade * tipTint, LeafNormal(across, tangent, side, pos, groundNormal, 0.8));
}
)";

// Moss: low cushions of small, broad leaflets fanned out from a point and lying close along the surface they grow
// from, whichever way it faces, their tips curling away from it a little. It doesn't stir in the wind. Its leaflets
// take one of two tones each, lit as the surface under them is.
static const char* kMossLeafletVs = R"(
const vec3 MOSS_TONES[2] = vec3[2](vec3(132.0, 150.0, 58.0) / 255.0, vec3(74.0, 100.0, 36.0) / 255.0);
// A leaflet's width at each of its rows, as a share of its length: a narrow stalk, broadest a third of the way out
const float MOSS_PROFILE[3] = float[3](0.3, 0.8, 0.65);
// How far leaflets tilt off the surface, in radians, how far their tips curl away from it, and how far from the
// clump's center they start, as shares of their length and the clump's size
const vec2 MOSS_TILT = vec2(0.12, 0.55);
const float MOSS_CURL = 0.25;
const float MOSS_SPREAD = 0.45;
// Lifted off the surface by this much of their size, so the ground's own bumps don't swallow them
const float MOSS_LIFT = 0.06;

// A leaflet of a clump rooted at a point on a surface. Its seed and hash tell the clumps apart.
void MossLeaflet(vec3 root, vec3 surfaceNormal, vec3 light, vec2 seed, vec4 clumpHash, int leaflet, float size) {
    vec2 leaf = LeafVertex();
    float t = leaf.x, side = leaf.y;
    int row = min(int(t * float(BLADE_ROWS) + 0.5), BLADE_ROWS - 1);
    vec4 h = Hash4(seed * 1.37 + float(leaflet) * 17.13);
    vec3 n = surfaceNormal;
    vec3 tangent1 = normalize(cross(abs(n.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), n));
    vec3 tangent2 = cross(n, tangent1);
    float angle = float(leaflet) * GOLDEN_ANGLE + clumpHash.x * 6.2832;
    vec3 outward = cos(angle) * tangent1 + sin(angle) * tangent2;
    vec3 across = cross(n, outward);
    float len = size * (0.6 + 0.5 * h.x);
    float tilt = mix(MOSS_TILT.x, MOSS_TILT.y, h.z);
    vec3 dir = outward * cos(tilt) + n * sin(tilt);
    vec3 start = root + n * size * MOSS_LIFT + outward * size * MOSS_SPREAD * sqrt(h.y);
    vec3 pos = start + dir * len * t + n * len * MOSS_CURL * t * t;
    // Ragged edges: each row's width varies from leaflet to leaflet
    float ragged = 0.7 + 0.6 * Hash4(h.xy * 7.1 + float(row)).x;
    pos += across * side * len * MOSS_PROFILE[row] * ragged * 0.5;
    vec3 tangent = normalize(dir + n * 2.0 * MOSS_CURL * t);
    float shade = mix(0.6, 1.1, t) * (0.85 + 0.3 * h.x);
    Emit(pos, light * MOSS_TONES[int(h.w < 0.5)] * shade, LeafNormal(across, tangent, side, pos, n, 0.6));
}
)";

// Moss on the ground map: the clumps the kinds' shares give moss
static const char* kGroundMossVsMain = R"(
void main() {
    Clump clump = ThisClump();
    float reachFade = ThinScale(ClumpLevel(clump), distance(clump.root, uEye.xz));
    Ground ground;
    bool found = GroundUnder(clump.root, ground);
    if (!found || ClumpKind(clump, ground) != PLANT_MOSS || clump.hash.z >= uDensity * ground.chance ||
        reachFade <= 0.0) {
        Collapse();
        return;
    }
    MossLeaflet(GroundPoint(clump, ground), GroundNormal(ground), GroundColor(ground), clump.cellKey, clump.hash,
                ThisLeaf(), MOSS_SIZE * ground.fullness * reachFade);
}
)";

// Moss on walls whose growth maps grow it, scattered evenly over each triangle: an instance draws uInstanceClumps of a
// triangle's clumps, starting from its first and taking every step'th (aClumps: triangle, first, count, step). The
// triangles' corners come in uWallTris, three texels each: x y z u0, v0 u1 v1 and the lit shade, then the rest of it.
static const char* kWallMossVsMain = R"(
layout(location = 0) in ivec4 aClumps;
uniform sampler2D uWallTris;
uniform sampler2D uGrowth0;
uniform sampler2D uGrowth1;
uniform vec2 uHasGrowth; // Texture 0's and 1's
uniform float uShare;
uniform vec3 uTint;
uniform int uClumpVerts;

// Spread over the triangle as evenly as an R2 sequence lays points
const vec2 R2_STEP = vec2(0.7548776662, 0.5698402910);

struct Corner {
    vec3 pos;
    vec2 uv0;
    vec2 uv1;
    vec3 shade;
};

vec4 WallTexel(int index) {
    int width = textureSize(uWallTris, 0).x;
    return texelFetch(uWallTris, ivec2(index % width, index / width), 0);
}

Corner CornerAt(int index) {
    vec4 a = WallTexel(index * 3), b = WallTexel(index * 3 + 1), c = WallTexel(index * 3 + 2);
    Corner corner;
    corner.pos = a.xyz;
    corner.uv0 = vec2(a.w, b.x);
    corner.uv1 = b.yz;
    corner.shade = vec3(b.w, c.xy);
    return corner;
}

// The share of clumps that grow moss, mixed as the textures are. A texture without a map takes the other's.
float MossAmount(vec2 uv0, vec2 uv1) {
    float m0 = uHasGrowth.x > 0.5 ? CombinedAmount(KindAmounts(textureLod(uGrowth0, uv0, 0.0), KIND_MOSS)) : 0.0;
    float m1 = uHasGrowth.y > 0.5 ? CombinedAmount(KindAmounts(textureLod(uGrowth1, uv1, 0.0), KIND_MOSS)) : 0.0;
    if (uHasGrowth.x > 0.5 && uHasGrowth.y > 0.5) {
        return mix(m0, m1, uShare);
    }
    return uHasGrowth.x > 0.5 ? m0 : m1;
}

// Every clump grows out to the first share of the reach, every second to the second, every fourth to the reach
int WallClumpLevel(int clump) {
    return (clump & 3) == 0 ? 2 : ((clump & 1) == 0 ? 1 : 0);
}

void main() {
    int clump = aClumps.y + (gl_VertexID / uClumpVerts) * aClumps.w;
    if (clump >= aClumps.z) {
        Collapse();
        return;
    }
    int tri = aClumps.x * 3;
    Corner a = CornerAt(tri), b = CornerAt(tri + 1), c = CornerAt(tri + 2);
    // Seeded by where the triangle lies, so each keeps its moss however the triangles captured change
    vec2 triSeed = Hash4(a.pos.xz * 0.0137 + a.pos.y * 0.0071 + b.pos.xy * 0.0113).xy * 1000.0;
    vec2 at = fract(Hash4(triSeed).xy + float(clump) * R2_STEP);
    if (at.x + at.y > 1.0) {
        at = 1.0 - at;
    }
    vec3 w = vec3(1.0 - at.x - at.y, at);
    vec3 root = a.pos * w.x + b.pos * w.y + c.pos * w.z;
    vec2 seed = triSeed + float(clump) * vec2(1.618, 2.414);
    vec4 hash = Hash4(seed);
    float amount = MossAmount(a.uv0 * w.x + b.uv0 * w.y + c.uv0 * w.z, a.uv1 * w.x + b.uv1 * w.y + c.uv1 * w.z);
    float reachFade = ThinScale(WallClumpLevel(clump), distance(root, uEye));
    if (hash.z >= uDensity * amount || reachFade <= 0.0) {
        Collapse();
        return;
    }
    // Front faces turn counter-clockwise
    vec3 normal = normalize(cross(b.pos - a.pos, c.pos - a.pos));
    vec3 light = (a.shade * w.x + b.shade * w.y + c.shade * w.z) * uTint;
    MossLeaflet(root, normal, light, seed, hash, (gl_VertexID % uClumpVerts) / BLADE_VERTS,
                MOSS_SIZE * Fullness(amount) * reachFade);
}
)";

// Every plant writes the G-buffer like the game's opaque surfaces: no material maps, and the leaf's own normal, marked
// as grass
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
    // The marker tells the lighting the normal already faces the right way, which it can't tell from depth on blades
    oSurfaceNormal = vec4(normalize(vNormal) * 0.5 + 0.5, GRASS_NORMAL_ALPHA);
    oRelief = vec4(0.0);
}
)";

} // namespace Fast::PostFxShaders
