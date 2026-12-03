#pragma once

// GLSL for post-fx plants: a top-down map of the ground the world drew, and the grass and moss grown from it; moss and
// vines on walls, and the maps that keep vine leaves apart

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
// The kind codes a growth map gives plants: lawn takes the ground's color, town grass and the lichens have tones of
// their own
const int KIND_LAWN = 0;
const int KIND_TOWN_GRASS = 1;
const int KIND_LOBES = LOBE_KIND;
const int KIND_CUPS = CUP_KIND;
const int KIND_VINES = VINE_KIND;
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
// growth map says where plants grow (a). Kinds: the shares of the plants that are town grass (r), lobe lichen (g) and
// cup lichen (b), and how much of the texel this surface covers (a). Overlays blend their color, g and b and kinds
// over what is below them, so a dirt path drawn over a grass floor clears the grass under it. Without a growth map,
// the ground must lie on a grass floor, and its green texels are the grass. With one, any floor will do and the map
// says where grass grows; the ground's color is weighted by how green it is, a little even where it isn't, so that
// bare ground's own color is kept and the green around it outweighs it. Town grass and moss have colors of their own, so theirs is only the ground's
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
uniform float uUnmappedCups; // The share of that moss that is cup lichen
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

// The plants' amount (x) and the shares of it that are town grass (y), lobe lichen (z) and cup lichen (w)
vec4 PlantGrowth(vec4 texel) {
    vec2 town = KindAmounts(texel, KIND_TOWN_GRASS);
    vec2 lobes = KindAmounts(texel, KIND_LOBES);
    vec2 cups = KindAmounts(texel, KIND_CUPS);
    vec2 plants = KindAmounts(texel, KIND_LAWN) + town + lobes + cups;
    float total = plants.x + plants.y;
    vec3 shares = vec3(town.x + town.y, lobes.x + lobes.y, cups.x + cups.y) / max(total, 1e-6);
    return vec4(CombinedAmount(plants), shares);
}

// Mixed as the textures are. A texture without a map takes the other's.
vec4 Growth() {
    vec4 g0 = uHasGrowth.x > 0.5 ? PlantGrowth(texture(uGrowth0, vUv0)) : vec4(0.0);
    vec4 g1 = uHasGrowth.y > 0.5 ? PlantGrowth(texture(uGrowth1, vUv1)) : vec4(0.0);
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
    vec4 growth = grows ? Growth() : vec4(0.0, 0.0, vec2(1.0 - uUnmappedCups, uUnmappedCups) * uUnmappedMoss);
    vec3 shares = growth.yzw;
    float ownColors = shares.x + shares.y + shares.z;
    float grass = Grassiness(albedo);
    float weight = (grows ? mix(mix(GROWTH_COLOR_FLOOR, 1.0, grass), 1.0, ownColors) : grass) * cover;
    // Plants with colors of their own keep only the light: the tint the textures are multiplied by, and the shade
    vec3 surface = mix(albedo, uTint, ownColors);
    oColor = vec4(surface * vShade * weight, cover);
    // An overlay's alpha is what it blends by; its own isn't kept
    oData = vec4(vHeight, weight, growth.x * cover, overlay ? cover : (grows ? 1.0 : 0.0));
    oKinds = vec4(shares * cover, cover);
}
)";

// Plants are triangle strips generated from the vertex id: leaves (blades of grass, leaflets of moss) each a strip
// zigzagging up BLADE_ROWS rows to a point, joined into one strip by repeating each leaf's first and last vertex
// (BLADE_VERTS in all). BLADE_ROWS, BLADE_VERTS, TILES_PER_DRAW, NO_GROUND, THIN_REACH, THIN_GROWTH, FAR_BLADES and
// FEWER_BLADES come from the backend, as do the plants' codes in growth maps (LOBE_KIND, CUP_KIND, VINE_KIND) and the
// vines' VINE_ROWS, VINE_STEMS, VINE_MAIN_LEAVES, VINE_BRANCH_LEAVES, IVY_LEAF_VERTS and LEAF_CLAIMS_SIZE, and the
// walls' WALL_TRIS_WIDTH. Every plant's vertex shader
// starts with this: the view, the outputs the plants' fragment shader takes, the wind and the leaves' shared shape.
static const char* kPlantVsBase = R"(
uniform mat4 uViewProj;
uniform vec3 uEye;
uniform float uFogMul;
uniform float uFogOffset;
uniform float uDensity;
uniform float uReach;
uniform float uTime;
out vec3 vColor;
out vec3 vNormal;
out float vFog;

const int BLADE_POINTS = BLADE_VERTS - 2; // Without the repeated ends
const float GOLDEN_ANGLE = 2.39996;
// What a clump grows
const int PLANT_LAWN = 0;
const int PLANT_TOWN_GRASS = 1;
const int PLANT_LOBES = 2;
const int PLANT_CUPS = 3;

vec4 Hash4(vec2 p) {
    vec4 p4 = fract(vec4(p.xyxy) * vec4(0.1031, 0.1030, 0.0973, 0.1099));
    p4 += dot(p4, p4.wzxy + 33.33);
    return fract((p4.xxyz + p4.yzzw) * p4.zywx);
}

// Smooth noise, 0 to 1: random values on a lattice of unit cells, blended across each cell
float ValueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    vec2 u = f * f * (3.0 - 2.0 * f);
    float a = Hash4(i).x, b = Hash4(i + vec2(1.0, 0.0)).x;
    float c = Hash4(i + vec2(0.0, 1.0)).x, d = Hash4(i + vec2(1.0, 1.0)).x;
    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

// The way the wind blows over the ground
const vec3 WIND_DIR = vec3(0.912, 0.0, 0.410);
// Town grass's blades, half one tone and half the other, lit as the ground under them is; vine leaves take them too
const vec3 TOWN_GRASS_TONES[2] = vec3[2](vec3(105.0, 129.0, 38.0) / 255.0, vec3(129.0, 137.0, 57.0) / 255.0);

// The wind where a plant grows, in slow gusts across the field and a faster flutter, along its direction over the ground
vec3 Wind(vec3 base) {
    float gust = sin(dot(base.xz, WIND_DIR.xz) * 0.012 - uTime * 1.3) * 0.6 +
                 sin(dot(base.xz, vec2(-0.021, 0.017)) + uTime * 3.1) * 0.25;
    return WIND_DIR * gust;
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
// grid of cells fixed in the world, uClumpVerts / BLADE_VERTS leaves a clump and uInstanceClumps clumps an instance,
// over tiles of uTileCells by uTileCells cells, every uCellStride'th cell of the grid.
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
    vec3 upTo = vec3(ground.kinds.g, ground.kinds.g + ground.kinds.b, ground.kinds.g + ground.kinds.b + ground.kinds.r);
    return roll < upTo.x ? PLANT_LOBES : (roll < upTo.y ? PLANT_CUPS : (roll < upTo.z ? PLANT_TOWN_GRASS : PLANT_LAWN));
}

// The lichens draw in a pass of their own
bool IsMoss(int kind) {
    return kind == PLANT_LOBES || kind == PLANT_CUPS;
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
    vec3 bend = outward * lean + Wind(base) * uWind;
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
    if (!found || !grows || IsMoss(kind) || reachFade <= 0.0 || blade >= BladeCount(dist, clump.large)) {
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

// Moss and lichen, low growth that lies along whatever surface it grows from and stays still in the wind. Each kind
// has a shape and its own settings; both take one pair of greens, lit as the surface under them is.
static const char* kMossVs = R"(
uniform float uClumpSize;
uniform float uClumpiness;
uniform vec3 uLobes; // Coverage, size and brightness
uniform vec3 uCups;

// Two directions along a surface, square to its normal and each other
void SurfaceFrame(vec3 n, out vec3 tangent1, out vec3 tangent2) {
    tangent1 = normalize(cross(abs(n.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), n));
    tangent2 = cross(n, tangent1);
}

// This vertex's row of its leaf, the point being the last
int LeafRow() {
    return int(LeafVertex().x * float(BLADE_ROWS) + 0.5);
}

// Both take the greens of Great Bay Coast's grass, its light and its middle, made lighter or darker by their settings
const vec3 MOSS_TONES[2] = vec3[2](vec3(90.0, 110.0, 54.0) / 255.0, vec3(63.0, 81.0, 31.0) / 255.0);

// Lobe lichen: broad flat lobes in overlapping rosettes, hugging the surface, their edges ragged and curling up. How
// far along a lobe each row and its blunt end lie, and how wide it is there, as shares of its length.
const float LOBE_ALONG[4] = float[4](0.0, 0.35, 0.7, 0.88);
const float LOBE_WIDTH[4] = float[4](0.35, 0.95, 1.05, 0.0);

void LobeLichen(vec3 root, vec3 n, vec3 light, vec2 seed, vec4 clumpHash, int lobe, float size) {
    float side = LeafVertex().y;
    int row = LeafRow();
    vec4 h = Hash4(seed * 1.37 + float(lobe) * 17.13);
    vec3 tangent1, tangent2;
    SurfaceFrame(n, tangent1, tangent2);
    float angle = float(lobe) * GOLDEN_ANGLE + clumpHash.x * 6.2832;
    vec3 outward = cos(angle) * tangent1 + sin(angle) * tangent2;
    vec3 across = cross(n, outward);
    float len = size * (0.55 + 0.45 * h.x);
    float tilt = mix(0.05, 0.3, h.z);
    vec3 dir = outward * cos(tilt) + n * sin(tilt);
    vec3 start = root + n * size * 0.04 + outward * size * 0.4 * sqrt(h.y);
    float along = LOBE_ALONG[row];
    // Ragged, wavy edges: each row's width and curl vary from lobe to lobe
    vec4 r = Hash4(h.xy * 7.1 + float(row));
    float width = len * LOBE_WIDTH[row] * (0.75 + 0.5 * r.x);
    vec3 pos = start + dir * len * along + across * side * width * 0.5;
    pos += n * len * (abs(side) * (0.1 + 0.2 * r.y) + 0.04 * along);
    float shade = mix(0.75, 1.1, along + 0.3 * abs(side)) * (0.9 + 0.2 * h.x) * uLobes.z;
    Emit(pos, light * MOSS_TONES[int(h.w < 0.5)] * shade, LeafNormal(across, dir, side, pos, n, 0.5));
}

// Cup lichen: tiny stalks standing off the surface, each flaring to a cup at its top, two crossed strips a stalk. How
// high up a stalk each row and its top lie, and how wide it is there, as shares of its height.
const float CUP_HEIGHT[4] = float[4](0.0, 0.6, 0.88, 0.93);
const float CUP_WIDTH[4] = float[4](0.14, 0.12, 0.55, 0.0);

void CupLichen(vec3 root, vec3 n, vec3 light, vec2 seed, vec4 clumpHash, int strip, float size) {
    float side = LeafVertex().y;
    int row = LeafRow();
    int stalk = strip / 2;
    vec4 h = Hash4(seed * 1.37 + float(stalk) * 17.13);
    vec3 tangent1, tangent2;
    SurfaceFrame(n, tangent1, tangent2);
    float angle = float(stalk) * GOLDEN_ANGLE + clumpHash.x * 6.2832;
    vec3 outward = cos(angle) * tangent1 + sin(angle) * tangent2;
    vec3 base = root + outward * size * 0.5 * sqrt(h.y);
    float height = size * (0.7 + 0.8 * h.x);
    vec3 up = normalize(n + outward * (h.z - 0.3) * 0.4);
    float spin = h.w * 3.1416 + float(strip % 2) * 1.5708;
    vec3 across = normalize(cos(spin) * tangent1 + sin(spin) * tangent2);
    vec3 pos = base + up * height * CUP_HEIGHT[row] + across * side * height * CUP_WIDTH[row] * 0.5;
    float shade = mix(0.7, 1.15, CUP_HEIGHT[row]) * (0.9 + 0.2 * h.x) * uCups.z;
    Emit(pos, light * MOSS_TONES[int(h.w < 0.5)] * shade, LeafNormal(across, up, side, pos, n, 0.4));
}

// Lichen grows in clumps: broad noise over the world, which the clumpiness cuts into patches, each kind its own. 1 in a
// clump's heart, falling to 0 between clumps. Walls run up the noise's second axis as they rise.
float MossClumping(int kind, vec3 pos) {
    vec2 p = (pos.xz + vec2(pos.y * 0.6, -pos.y * 0.6)) / max(uClumpSize, 1.0) + (kind == PLANT_CUPS ? 31.7 : 0.0);
    float n = ValueNoise(p) * 0.65 + ValueNoise(p * 2.7 + 17.0) * 0.35;
    return mix(1.0, smoothstep(0.42, 0.62, n), uClumpiness);
}

// Whether a clump of the kind grows, by its hash, where the ground gives clumps this chance and fullness, and how large.
// Clumps shrink toward their edges.
void MossGrowth(int kind, float chance, float fullness, float clumping, float hash, out bool grows, out float size) {
    vec3 settings = kind == PLANT_CUPS ? uCups : uLobes;
    grows = hash < settings.x * chance * clumping;
    size = settings.y * fullness * mix(0.6, 1.0, clumping);
}

void MossPlant(int kind, vec3 root, vec3 n, vec3 light, vec2 seed, vec4 clumpHash, int leaf, float size) {
    if (kind == PLANT_CUPS) {
        CupLichen(root, n, light, seed, clumpHash, leaf, size);
    } else {
        LobeLichen(root, n, light, seed, clumpHash, leaf, size);
    }
}
)";

// Lichen on the ground map: the clumps the kinds' shares give it
static const char* kGroundMossVsMain = R"(
void main() {
    Clump clump = ThisClump();
    float reachFade = ThinScale(ClumpLevel(clump), distance(clump.root, uEye.xz));
    Ground ground;
    bool found = GroundUnder(clump.root, ground);
    int kind = ClumpKind(clump, ground);
    vec3 root = GroundPoint(clump, ground);
    bool grows;
    float size;
    MossGrowth(kind, ground.chance, ground.fullness, MossClumping(kind, root), clump.hash.z, grows, size);
    if (!found || !IsMoss(kind) || !grows || reachFade <= 0.0) {
        Collapse();
        return;
    }
    MossPlant(kind, root, GroundNormal(ground), GroundColor(ground), clump.cellKey, clump.hash, ThisLeaf(),
              size * reachFade);
}
)";

// Plants on walls whose growth maps grow them. A moss instance draws uInstanceClumps of a triangle's clumps, spread
// evenly over it, starting from its first and taking every step'th (aClumps: triangle, first, count, step); a vine
// instance draws one plant the backend chose (aClumps: triangle, then as float bits where on it the plant's top is and
// the height it roots at). The triangles' corners come in uWallTris, three texels each: x y z u0, v0 u1 v1 and the lit
// shade, then the rest of it.
static const char* kWallPlantsVs = R"(
layout(location = 0) in ivec4 aClumps;
uniform sampler2D uWallTris;
uniform sampler2D uGrowth0;
uniform sampler2D uGrowth1;
uniform vec2 uHasGrowth; // Texture 0's and 1's
uniform float uShare;
uniform vec3 uTint;
uniform int uClumpVerts;
// The game's ambient light and its light from the sun or moon, and whether this wall's shade is the game's lighting
uniform vec3 uAmbientColor;
uniform vec3 uLightColor;
uniform vec3 uLightDir;
uniform float uWallLit;

// Spread over the triangle as evenly as an R2 sequence lays points
const vec2 R2_STEP = vec2(0.7548776662, 0.5698402910);

struct Corner {
    vec3 pos;
    vec2 uv0;
    vec2 uv1;
    vec3 shade;
};

// Where a clump grows on its triangle
struct WallSpot {
    vec3 root;
    vec3 normal;
    vec3 light; // The light plants there take, tinted
    vec2 uv0;
    vec2 uv1;
    vec2 seed;
    vec4 hash;
};

vec4 WallTexel(int index) {
    return texelFetch(uWallTris, ivec2(index % WALL_TRIS_WIDTH, index / WALL_TRIS_WIDTH), 0);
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

// Seeded by where the triangle lies, so each keeps its plants however the triangles captured change
vec2 TriangleSeed(Corner a, Corner b) {
    return Hash4(a.pos.xz * 0.0137 + a.pos.y * 0.0071 + b.pos.xy * 0.0113).xy * 1000.0;
}

// The light plants on a wall take. A wall the game lights has a shade turned toward or away from its sun as the hours
// go, darker than its texture looks once the post-fx sun lights it, so its plants take the light the game gives a
// floor, as grass does: its ambient, and its sun or moon from above. Baked shade they take as it is. The post-fx sun
// shadows them as it does their wall.
vec3 WallLight(vec3 shade) {
    vec3 light = uWallLit > 0.5 ? min(uAmbientColor + uLightColor * max(uLightDir.y, 0.0), vec3(1.0)) : shade;
    return light * uTint;
}

// The spot at a share of the way along the triangle's second and third sides
WallSpot SpotOn(Corner a, Corner b, Corner c, vec2 at, vec2 seed) {
    WallSpot spot;
    vec3 w = vec3(1.0 - at.x - at.y, at);
    spot.root = a.pos * w.x + b.pos * w.y + c.pos * w.z;
    // Front faces turn counter-clockwise
    spot.normal = normalize(cross(b.pos - a.pos, c.pos - a.pos));
    spot.light = WallLight(a.shade * w.x + b.shade * w.y + c.shade * w.z);
    spot.uv0 = a.uv0 * w.x + b.uv0 * w.y + c.uv0 * w.z;
    spot.uv1 = a.uv1 * w.x + b.uv1 * w.y + c.uv1 * w.z;
    spot.seed = seed;
    spot.hash = Hash4(seed);
    return spot;
}

void TriangleCorners(int tri, out Corner a, out Corner b, out Corner c) {
    a = CornerAt(tri * 3);
    b = CornerAt(tri * 3 + 1);
    c = CornerAt(tri * 3 + 2);
}

// This vertex's clump on its triangle, false past the triangle's last
bool ThisWallSpot(out WallSpot spot, out int clump) {
    clump = aClumps.y + (gl_VertexID / uClumpVerts) * aClumps.w;
    if (clump >= aClumps.z) {
        return false;
    }
    Corner a, b, c;
    TriangleCorners(aClumps.x, a, b, c);
    vec2 triSeed = TriangleSeed(a, b);
    vec2 at = fract(Hash4(triSeed).xy + float(clump) * R2_STEP);
    if (at.x + at.y > 1.0) {
        at = 1.0 - at;
    }
    spot = SpotOn(a, b, c, at, triSeed + float(clump) * vec2(1.618, 2.414));
    return true;
}

// The amount of a kind its growth maps give a spot, mixed as the textures are. A texture without a map takes the
// other's.
float WallAmount(WallSpot spot, int kind) {
    float m0 = uHasGrowth.x > 0.5 ? CombinedAmount(KindAmounts(textureLod(uGrowth0, spot.uv0, 0.0), kind)) : 0.0;
    float m1 = uHasGrowth.y > 0.5 ? CombinedAmount(KindAmounts(textureLod(uGrowth1, spot.uv1, 0.0), kind)) : 0.0;
    if (uHasGrowth.x > 0.5 && uHasGrowth.y > 0.5) {
        return mix(m0, m1, uShare);
    }
    return uHasGrowth.x > 0.5 ? m0 : m1;
}
)";

// Lichen on walls
static const char* kWallMossVsMain = R"(
// Every clump grows out to the first share of the reach, every second to the second, every fourth to the reach
int WallClumpLevel(int clump) {
    return (clump & 3) == 0 ? 2 : ((clump & 1) == 0 ? 1 : 0);
}

void main() {
    WallSpot spot;
    int clump;
    if (!ThisWallSpot(spot, clump)) {
        Collapse();
        return;
    }
    vec2 lichen = vec2(WallAmount(spot, KIND_LOBES), WallAmount(spot, KIND_CUPS));
    // Each clump is one kind, rolled against their shares
    int kind = spot.hash.w * (lichen.x + lichen.y) < lichen.x ? PLANT_LOBES : PLANT_CUPS;
    float reachFade = ThinScale(WallClumpLevel(clump), distance(spot.root, uEye));
    bool grows;
    float size;
    float amount = CombinedAmount(lichen);
    MossGrowth(kind, amount, Fullness(amount), MossClumping(kind, spot.root), spot.hash.z, grows, size);
    if (!grows || reachFade <= 0.0) {
        Collapse();
        return;
    }
    MossPlant(kind, spot.root, spot.normal, spot.light, spot.seed, spot.hash, (gl_VertexID % uClumpVerts) / BLADE_VERTS,
              size * reachFade);
}
)";

// Ivy climbing walls. Each plant's top is a spot the growth map paints and it roots on the floor below, which the
// backend found; it chose fewer of the spots the higher above their floors they lie, so a painted wall is thick with
// stems near the floor and fewer reach higher. A plant is a main stem and up to five branches, each a flat strip along
// the wall of VINE_ROWS rows, curving through a few points that turn it this way and that; then its leaves,
// IVY_LEAF_VERTS each: a short stem out from the stalk, then a three-lobed blade lying along the wall, cupped a little
// along its middle.
static const char* kWallVinesVsMain = R"(
uniform vec4 uVineStems;  // Winding, wandering, chance of each split, stalk width
uniform vec2 uVineLeaves; // Leaf size, spacing between leaves
uniform vec3 uVineSway;   // How far the wind moves leaves, how stiff they are, and how much they bounce

const int STALK_POINTS = 2 * (VINE_ROWS + 1);
const int STALK_VERTS = STALK_POINTS + 2; // With the repeated ends
const int STEMS = VINE_STEMS;
// Each stem's parent: the first three branches leave the main stem, the last two the first two branches
const int STEM_PARENT[STEMS] = int[STEMS](0, 0, 0, 0, 1, 2);
// Leaves the main stem grows at most, and each branch
const int MAIN_LEAVES = VINE_MAIN_LEAVES;
const int BRANCH_LEAVES = VINE_BRANCH_LEAVES;
const int LEAVES = MAIN_LEAVES + (STEMS - 1) * BRANCH_LEAVES;
const float STALK_STANDOFF = 0.25; // World units off the wall, clear of its depth
// A stem curves through points about this far apart along it, at most SEGMENTS of them past its start, each turning
// it off its way by up to the winding in radians
const float SEGMENT_LENGTH = 16.0;
const int SEGMENTS = 8;
const float TURN = 0.6;
// Radians off straight up a stem may turn: nearly sideways, never down
const float STEEPEST = 1.45;
// The leaves' darker green with a tenth of bark's brown
const vec3 STALK_TONE = vec3(104.0, 125.0, 39.0) / 255.0;
// An ivy leaf's outline, as shares of its length: down its middle from where its stem joins to its tip (x), and the
// edge beside each of those points (along, across). The base curls back past the stem, a side lobe reaches out, then
// the edge narrows in and runs to the pointed tip.
const int LEAF_ROWS = 5;
const float LEAF_MID[5] = float[5](0.0, 0.1, 0.3, 0.6, 1.0);
const vec2 LEAF_EDGE[5] = vec2[5](vec2(-0.1, 0.24), vec2(0.12, 0.52), vec2(0.36, 0.22), vec2(0.62, 0.2), vec2(1.0, 0.0));
// Each half of a leaf is a strip from its middle to its edge: the stem's two rows, then the blade's
const int HALF_POINTS = 2 * (LEAF_ROWS + 2);
const int HALF_VERTS = HALF_POINTS + 2; // With the repeated ends
const float PETIOLE = 0.35;             // The stem's length, as a share of the leaf's
const float CUP = 0.2;                  // How far forward of its middle a half's edge lies, for each unit across
// The two halves' shades, around the grass's own: the lower, which the cup turns to the sky, and the upper
const vec2 HALF_SHADES = vec2(1.08, 0.8);
// Vines take the sun's shadows as the wall they lie on does: their normals lean this far toward its, and they mark
// themselves as plants on walls. Turned up as grass's are, the shadow map's lookup, which allows less for error the
// more squarely a surface faces the sun, would find them behind the wall.
const float WALL_SHARE = 0.8;
// Grown leaves are much the same size. Only the newest, within this many leaf sizes of a stem's end, are smaller,
// down to this share of the rest's at its very end.
const float NEW_GROWTH = 1.5;
const float NEWEST_LEAF = 0.35;
// Leaves are springy: the wind pulls each one its way, and it bounces between there and where it rests rather than
// staying pulled, as many times a second as its stiffness has it, from the first to the second
const vec2 BOUNCE_RATE = vec2(0.6, 3.0);
// Radians a leaf turns on its stem for each leaf length the wind pulls its tip, about
const float LEAF_SWING = 1.0;
// Tangents of the angle a leaf's blade tilts out from the wall at rest, the least and most, about 5 and 10 degrees
const vec2 REST_TILT = vec2(0.09, 0.18);
// World units a leaf's tip keeps clear of a flat wall when the wind turns it in, and the sine of the turn over which
// it eases to a stop there
const float WALL_CLEARANCE = 0.3;
const float WALL_EASE = 0.08;

// The plant this vertex draws part of
struct Plant {
    vec3 root;
    vec3 up;   // Up the wall
    vec3 side; // Across it
    vec3 normal;
    vec4 hash;
    vec2 seed;
    float heading;         // Radians off straight up the main stem sets out at
    float length[STEMS];
    float splitAt[STEMS];  // How far along its parent a branch sets out
    float away[STEMS];     // Radians a branch turns off its parent's way
    float width[STEMS];    // Across where it sets out
};
Plant plant;

// One stem's way up the wall, across and up from the root: the points it curves through and its heading at each
struct Curve {
    vec2 points[SEGMENTS + 1];
    float headings[SEGMENTS + 1];
    float segment; // World units along it between points
    int segments;
};
Curve curve;

vec2 HeadingDir(float heading) {
    return vec2(sin(heading), cos(heading));
}

// Turned smoothly back from going down
float Upward(float heading) {
    return STEEPEST * tanh(heading / STEEPEST);
}

// The curve of a stem setting out from start at a heading: each point turns it off that heading by its own amount
void CurveStem(int stem, vec2 start, float heading) {
    float len = plant.length[stem];
    curve.segments = clamp(int(ceil(len / SEGMENT_LENGTH)), 1, SEGMENTS);
    curve.segment = len / float(curve.segments);
    curve.points[0] = start;
    curve.headings[0] = Upward(heading);
    for (int k = 1; k <= curve.segments; k++) {
        float turn = (Hash4(plant.seed * 1.37 + float(stem * 8 + k) * 3.11).x * 2.0 - 1.0) * TURN * uVineStems.x;
        curve.headings[k] = Upward(heading + turn);
        float middle = 0.5 * (curve.headings[k - 1] + curve.headings[k]);
        curve.points[k] = curve.points[k - 1] + HeadingDir(middle) * curve.segment;
    }
}

// A point s world units along the curve, and the way it runs there: smooth through its points, keeping to their headings
vec2 CurvePoint(float s, out vec2 dir) {
    int k = min(int(s / curve.segment), curve.segments - 1);
    float t = clamp(s / curve.segment - float(k), 0.0, 1.0);
    vec2 p0 = curve.points[k], p1 = curve.points[k + 1];
    vec2 m0 = HeadingDir(curve.headings[k]) * curve.segment, m1 = HeadingDir(curve.headings[k + 1]) * curve.segment;
    float t2 = t * t, t3 = t2 * t;
    dir = normalize((6.0 * t2 - 6.0 * t) * (p0 - p1) + (3.0 * t2 - 4.0 * t + 1.0) * m0 + (3.0 * t2 - 2.0 * t) * m1);
    return (2.0 * t3 - 3.0 * t2 + 1.0) * p0 + (t3 - 2.0 * t2 + t) * m0 + (3.0 * t2 - 2.0 * t3) * p1 + (t3 - t2) * m1;
}

// Curves the stem, from the main one out along the branches it sets out from
void CurveTo(int stem) {
    int parent = STEM_PARENT[stem];
    int chain[3] = int[3](0, parent == 0 ? stem : parent, stem);
    int links = stem == 0 ? 0 : (parent == 0 ? 1 : 2);
    CurveStem(0, vec2(0.0), plant.heading);
    for (int i = 1; i <= links; i++) {
        int next = chain[i];
        vec2 dir;
        vec2 start = CurvePoint(plant.splitAt[next], dir);
        CurveStem(next, start, atan(dir.x, dir.y) + plant.away[next]);
    }
}

vec3 WallPoint(vec2 offset) {
    return plant.root + plant.side * offset.x + plant.up * offset.y;
}

vec3 WallDir(vec2 dir) {
    return plant.side * dir.x + plant.up * dir.y;
}

// Thinner toward its end
float StemWidth(int stem, float s) {
    return plant.width[stem] * mix(1.0, 0.35, s / max(plant.length[stem], 1.0));
}

// Branches set out from their parent low down, most stay short, and a few climb nearly as far as their parent has left
void GrowBranch(int b) {
    int parent = STEM_PARENT[b];
    vec4 h = Hash4(plant.seed * 0.71 + float(b) * 13.7);
    float parentLength = plant.length[parent];
    plant.splitAt[b] = parentLength * mix(0.05, 0.7, h.x);
    bool splits = parentLength > 4.0 && h.y < uVineStems.z;
    plant.length[b] = splits ? (parentLength - plant.splitAt[b]) * (0.15 + 0.85 * h.z * h.z) : 0.0;
    plant.away[b] = (b % 2 == 0 ? 1.0 : -1.0) * (0.08 + 0.9 * uVineStems.y) * (0.6 + 0.6 * h.w);
    plant.width[b] = StemWidth(parent, plant.splitAt[b]) * 0.8;
}

// The plant topping out at a spot, rooted at a height below it. The backend chose the spot by the growth map's amount
// there; false only where the wall has no way up.
bool GrowPlant(WallSpot spot, float rootY, float scale) {
    plant.normal = spot.normal;
    plant.hash = spot.hash;
    plant.seed = spot.seed;
    vec3 up = vec3(0.0, 1.0, 0.0) - spot.normal * spot.normal.y;
    if (length(up) < 0.3) {
        return false;
    }
    plant.up = normalize(up);
    plant.side = cross(plant.normal, plant.up);
    float height = max(spot.root.y - rootY, 2.0);
    float along = height / plant.up.y;
    plant.root = spot.root - plant.up * along;
    // The main stem wanders less than its branches, and grows long enough to reach about the spot
    plant.heading = uVineStems.y * STEEPEST * 0.75 * (spot.hash.x * 2.0 - 1.0);
    plant.length[0] = along * (0.95 + 0.15 * spot.hash.y) / max(cos(plant.heading), 0.4);
    plant.width[0] = uVineStems.w * scale * mix(0.6, 1.0, min(along / 60.0, 1.0));
    for (int b = 1; b < STEMS; b++) {
        GrowBranch(b);
    }
    return true;
}

void VineStalk(int stem, int vertex, vec3 light) {
    float len = plant.length[stem];
    if (len <= 0.0) {
        Collapse();
        return;
    }
    CurveTo(stem);
    int k = clamp(vertex - 1, 0, STALK_POINTS - 1);
    float t = float(k / 2) / float(VINE_ROWS);
    float side = float(k % 2) * 2.0 - 1.0;
    float s = t * len;
    vec2 dir;
    vec3 center = WallPoint(CurvePoint(s, dir));
    vec3 tangent = WallDir(dir);
    vec3 across = normalize(cross(plant.normal, tangent));
    vec3 pos = center + across * side * StemWidth(stem, s) * 0.5 + plant.normal * STALK_STANDOFF;
    float shade = (1.0 - 0.3 * abs(side)) * 0.9;
    Emit(pos, light * STALK_TONE * shade, LeafNormal(across, tangent, side, pos, plant.normal, WALL_SHARE));
}

// Which stem a leaf grows on and where along it: the main stem's first, then each branch's
void LeafPlace(int leaf, out int stem, out int index, out float spacing) {
    stem = leaf < MAIN_LEAVES ? 0 : 1 + (leaf - MAIN_LEAVES) / BRANCH_LEAVES;
    index = leaf < MAIN_LEAVES ? leaf : (leaf - MAIN_LEAVES) % BRANCH_LEAVES;
    // Spread further apart on stems too long for their leaves at the set spacing
    float most = float(stem == 0 ? MAIN_LEAVES : BRANCH_LEAVES);
    spacing = max(uVineLeaves.y, plant.length[stem] / most);
}

// A point of a leaf's half, as shares of its length: along its middle (x) and out to its edge (y). The first two rows
// are its stem's, which only the first half draws.
vec2 LeafPoint(int row, bool edge, float halfSide) {
    if (row < 2) {
        return vec2(0.0, edge && halfSide < 0.0 ? 0.05 : 0.0);
    }
    int r = row - 2;
    return edge ? LEAF_EDGE[r] : vec2(LEAF_MID[r], 0.0);
}

// A leaf's frame: where its stem leaves the stalk and meets the blade, the way the blade's middle runs, across it,
// and the way its face looks
struct Leaf {
    vec3 node;
    vec3 base;
    vec3 along;
    vec3 across;
    vec3 face;
    float size;
    float grown; // 0 for the newest at a stem's very end, 1 once grown
    int stem;
    vec4 hash;
};

// Leaves alternate sides up a stalk. Each stem reaches out to the side and a little off the wall; its blade lies
// nearly flat along the wall, mostly pointing down and away, its tip tilted out.
bool PlaceLeaf(int leaf, float scale, out Leaf l) {
    int stem, index;
    float spacing;
    LeafPlace(leaf, stem, index, spacing);
    l.stem = stem;
    l.hash = Hash4(plant.hash.xy * 3.7 + float(leaf) * 5.31);
    float len = plant.length[stem];
    // A branch's first leaf grows a spacing out from where it splits, clear of its parent's leaves there
    float s = (float(index) + (stem == 0 ? 0.4 : 1.4) + 0.4 * l.hash.x) * spacing;
    if (len <= 0.0 || s > len) {
        return false;
    }
    CurveTo(stem);
    vec2 dir;
    l.node = WallPoint(CurvePoint(s, dir)) + plant.normal * STALK_STANDOFF;
    float alt = (index % 2 == 0) == (l.hash.y < 0.5) ? 1.0 : -1.0;
    l.grown = smoothstep(0.0, NEW_GROWTH * uVineLeaves.x, len - s);
    l.size = uVineLeaves.x * scale * (0.9 + 0.1 * l.hash.z) * mix(NEWEST_LEAF, 1.0, l.grown);
    vec2 outward = vec2(dir.y, -dir.x) * alt;
    vec3 stemDir = normalize(WallDir(normalize(outward + dir * 0.3)) + plant.normal * 0.35);
    l.base = l.node + stemDir * l.size * PETIOLE + plant.normal * l.hash.w * 0.15 * l.size;
    float turn = alt * (0.25 + 1.2 * l.hash.x);
    l.along = normalize(WallDir(vec2(sin(turn), -cos(turn))) + plant.normal * mix(REST_TILT.x, REST_TILT.y, l.hash.w));
    l.across = normalize(cross(plant.normal, l.along));
    l.face = normalize(cross(l.along, l.across));
    l.face *= sign(dot(l.face, plant.normal) + 1e-4);
    return true;
}

// How far the wind has a leaf's tip pulled from where it rests, in leaf lengths, a little off the wall as well and
// never into it. Without bounce a leaf sways with the grass's wind, both ways past rest as the grass does. With it,
// the wind always pulls leaves along its way, harder as the grass's gusts that way, and each bounces between rest and
// that pull at its own rate and time.
vec3 LeafPull(Leaf l) {
    vec4 h = Hash4(l.hash.xy * 9.7 + 1.3);
    vec3 sway = Wind(l.node);
    float rate = mix(BOUNCE_RATE.x, BOUNCE_RATE.y, uVineSway.y) * (0.8 + 0.4 * h.x);
    float bounce = 0.5 - 0.5 * cos((uTime * rate + h.y) * 6.2832);
    vec3 springy = WIND_DIR * (0.7 + 0.35 * dot(sway, WIND_DIR)) * bounce;
    vec3 pull = mix(sway, springy, uVineSway.z) * uVineSway.x;
    return pull + l.face * length(pull) * (0.4 + 0.4 * l.hash.w);
}

// v turned about a unit axis by the angle whose sine and cosine are given
vec3 Turn(vec3 v, vec3 axis, float sine, float cosine) {
    return v * cosine + cross(axis, v) * sine + axis * dot(axis, v) * (1.0 - cosine);
}

// Kept off the wall: the further the wind turns a blade toward it, the more it eases off, approaching the angle at
// which its tip would touch a flat wall without reaching it. Its stem holds it off the wall that far.
vec3 OffWall(Leaf l, vec3 tip) {
    float clearance = max(dot(l.base - plant.root, plant.normal) - WALL_CLEARANCE, 0.0);
    float least = -min(clearance / l.size, 1.0);
    float lean = dot(tip, plant.normal);
    float room = lean - least;
    if (room >= WALL_EASE) {
        return tip;
    }
    float eased = least + WALL_EASE * exp(room / WALL_EASE - 1.0);
    vec3 along = normalize(tip - plant.normal * lean + 1e-5);
    return along * sqrt(1.0 - eased * eased) + plant.normal * eased;
}

// The wind turns the whole blade on its stem, where they meet, without bending it
void SwingLeaf(inout Leaf l) {
    vec3 tip = OffWall(l, normalize(l.along + LeafPull(l) * LEAF_SWING));
    vec3 axis = cross(l.along, tip);
    float sine = length(axis);
    if (sine < 1e-5) {
        return;
    }
    axis /= sine;
    float cosine = dot(l.along, tip);
    l.along = tip;
    l.across = Turn(l.across, axis, sine, cosine);
    l.face = Turn(l.face, axis, sine, cosine);
}

// The spot this instance's plant tops out at
WallSpot ThisPlantSpot() {
    Corner a, b, c;
    TriangleCorners(aClumps.x, a, b, c);
    vec2 at = intBitsToFloat(aClumps.yz);
    return SpotOn(a, b, c, at, TriangleSeed(a, b) + at * 97.0);
}

// This instance's plant, and how large it grows this far off; false where none grows
bool GrowThisPlant(out WallSpot spot, out float scale) {
    spot = ThisPlantSpot();
    scale = 1.0 - smoothstep(uReach * 0.8, uReach, distance(spot.root, uEye));
    return scale > 0.0 && GrowPlant(spot, intBitsToFloat(aClumps.w), scale);
}
)";

// Draws each plant: its stalks, then its leaves
static const char* kVineDrawMain = R"(
void VineLeaf(int leaf, int vertex, float scale, vec3 light) {
    Leaf l;
    if (!PlaceLeaf(leaf, scale, l) || !LeafKept(l, scale)) {
        Collapse();
        return;
    }
    // Which half is upper is decided at rest, so the halves keep their shades as the leaf swings
    float halfSide = vertex < HALF_VERTS ? -1.0 : 1.0;
    bool upper = dot(l.across * halfSide, vec3(0.0, 1.0, 0.0)) + 0.05 * halfSide > 0.0;
    SwingLeaf(l);
    int k = clamp(vertex % HALF_VERTS - 1, 0, HALF_POINTS - 1);
    int row = k / 2;
    bool edge = k % 2 == 1;
    vec2 at = LeafPoint(row, edge, halfSide);
    // Its halves differ a little, and their edges lie forward of its middle
    float width = mix(0.85, 1.1, halfSide < 0.0 ? l.hash.z : l.hash.w);
    vec3 pos = row == 0 ? l.node + l.across * at.y * l.size
                        : l.base + (l.along * at.x + l.across * halfSide * at.y * width + l.face * at.y * CUP) * l.size;
    // Two tones: the upper half, which the cup turns from the sky, is shaded, and the blade darkens into its stem; its
    // middle is lighter
    vec3 halfNormal = normalize(l.face - l.across * halfSide * CUP);
    float shade = (upper ? HALF_SHADES.y : HALF_SHADES.x) * mix(0.85, 1.0, smoothstep(0.0, 0.45, at.x)) *
                  (edge ? 1.0 : 1.06) * (0.92 + 0.16 * l.hash.z);
    vec3 tone = row < 2 ? STALK_TONE : TOWN_GRASS_TONES[int(l.hash.y < 0.5)];
    vec3 facing = halfNormal * sign(dot(halfNormal, uEye - pos) + 1e-4);
    vec3 normal = normalize(mix(facing, plant.normal, WALL_SHARE));
    Emit(pos, light * tone * shade, normal);
}

void main() {
    WallSpot spot;
    float scale;
    if (!GrowThisPlant(spot, scale)) {
        Collapse();
        return;
    }
    int vertex = gl_VertexID % uClumpVerts;
    if (vertex < STALK_VERTS * STEMS) {
        VineStalk(vertex / STALK_VERTS, vertex % STALK_VERTS, spot.light);
    } else {
        int leafVertex = vertex - STALK_VERTS * STEMS;
        VineLeaf(leafVertex / IVY_LEAF_VERTS, leafVertex % IVY_LEAF_VERTS, scale, spot.light);
    }
}
)";

// Leaves keep room from other stems' leaves, so a thick patch of ivy doesn't pile them up. At the end of each world,
// for the next to draw by, every leaf within reach at rest claims a cell of a grid over the world, the strongest claim
// in each cell keeping it. The cells are small enough that any two leaves in one crowd each other, so the rest give
// way. Then each cell's leaf looks over the cells around it, and is marked to give way to a stronger claim from
// another stem within its room. Grown leaves claim before the newest at their stems' ends, the rest by chance. A claim
// holds where its leaf's middle is, and whose: its strength, its plant and its stem. Leaves claim at full size, so
// their claims are the same however far off the camera is.
static const char* kLeafRoomVs = R"(
// World units apart the middles of different stems' leaves keep, 0 to let them overlap
uniform float uLeafRoom;
uniform highp usampler2D uLeafClaims;
uniform sampler2D uLeafKeep;

// Where a leaf's middle lies at rest, at full size
vec3 LeafMiddle(Leaf l, float scale) {
    return l.node + (l.base - l.node + l.along * (0.45 * l.size)) / scale;
}

// Its plant and stem, never 0, which is no claim
uint LeafOwner(Leaf l) {
    uvec2 seed = floatBitsToUint(plant.seed);
    uint key = (seed.x * 2654435761u) ^ (seed.y * 2246822519u);
    return ((key >> 19) << 3) | uint(l.stem + 1);
}

// Its claim's strength and owner together, strength in the top 16 bits
uint LeafClaim(Leaf l) {
    float strength = 0.5 * l.grown + 0.5 * Hash4(l.hash.zw * 7.3 + 0.7).x;
    return (uint(clamp(strength, 0.0, 1.0) * 65535.0) << 16) | LeafOwner(l);
}

bool SameOwner(uint a, uint b) {
    return (a & 0xffffu) == (b & 0xffffu);
}

// Whether a claim is the leaf's own: its own claim, or one where it lies, in case another pass's hashes came out a
// little differently
bool OwnClaim(uvec4 held, vec3 middle, uint claim) {
    return held.w == claim || (held.w != 0u && distance(uintBitsToFloat(held.xyz), middle) < 0.01);
}

// Cells as wide as a cube whose corners lie the room apart
ivec3 ClaimCell(vec3 pos) {
    return ivec3(floor(pos / (uLeafRoom * 0.5773)));
}

// Grid cells share the claim map's texels by a hash: cells far apart may meet in one, which their claims' places tell
ivec2 ClaimTexel(ivec3 cell) {
    uvec3 c = uvec3(cell);
    uint h = (c.x * 73856093u) ^ (c.y * 19349663u) ^ (c.z * 83492791u);
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h &= uint(LEAF_CLAIMS_SIZE * LEAF_CLAIMS_SIZE - 1);
    return ivec2(h % uint(LEAF_CLAIMS_SIZE), h / uint(LEAF_CLAIMS_SIZE));
}

// Whether a leaf at rest has room: the claim in its cell is its own and kept, or another's too far off to be its
// cell's (from a cell sharing the texel), or its own stem's, which leaves aren't kept apart from
bool LeafKept(Leaf l, float scale) {
    if (uLeafRoom <= 0.0) {
        return true;
    }
    vec3 middle = LeafMiddle(l, scale);
    ivec2 texel = ClaimTexel(ClaimCell(middle));
    uvec4 held = texelFetch(uLeafClaims, texel, 0);
    uint claim = LeafClaim(l);
    if (OwnClaim(held, middle, claim)) {
        return texelFetch(uLeafKeep, texel, 0).r > 0.5;
    }
    return held.w == 0u || SameOwner(held.w, claim) || distance(uintBitsToFloat(held.xyz), middle) >= uLeafRoom;
}

// The point drawing into a texel of the claim map
vec4 ClaimPoint(ivec2 texel, float depth) {
    return vec4((vec2(texel) + 0.5) / float(LEAF_CLAIMS_SIZE) * 2.0 - 1.0, depth, 1.0);
}

// This point's leaf at rest and full size, one point for each of the plant's leaves; false where it has none. The
// backend passes only the plants within reach, so the claims don't change as the camera moves.
bool ThisRestingLeaf(out Leaf l) {
    gl_PointSize = 1.0;
    return GrowPlant(ThisPlantSpot(), intBitsToFloat(aClumps.w), 1.0) && PlaceLeaf(gl_VertexID, 1.0, l);
}
)";

static const char* kLeafClaimsVsMain = R"(
flat out highp uvec4 vClaim;
void main() {
    Leaf l;
    if (!ThisRestingLeaf(l)) {
        Collapse();
        return;
    }
    vec3 middle = LeafMiddle(l, 1.0);
    uint claim = LeafClaim(l);
    vClaim = uvec4(floatBitsToUint(middle), claim);
    // The strongest claim is the nearest
    float strength = float(claim >> 16) / 65535.0;
    gl_Position = ClaimPoint(ClaimTexel(ClaimCell(middle)), 0.999 - 1.998 * strength);
}
)";

static const char* kLeafClaimsFs = R"(
flat in highp uvec4 vClaim;
layout(location = 0) out highp uvec4 oClaim;
void main() {
    oClaim = vClaim;
}
)";

// Each cell's leaf, marked 0 in its texel of the keep map where a stronger claim from another stem lies within its room
static const char* kLeafKeepVsMain = R"(
flat out float vKeep;

bool Crowded(vec3 middle, uint claim) {
    ivec3 cell = ClaimCell(middle);
    for (int z = -2; z <= 2; z++) {
        for (int y = -2; y <= 2; y++) {
            for (int x = -2; x <= 2; x++) {
                uvec4 other = texelFetch(uLeafClaims, ClaimTexel(cell + ivec3(x, y, z)), 0);
                if (other.w > claim && !SameOwner(other.w, claim) &&
                    distance(uintBitsToFloat(other.xyz), middle) < uLeafRoom) {
                    return true;
                }
            }
        }
    }
    return false;
}

void main() {
    Leaf l;
    if (!ThisRestingLeaf(l)) {
        Collapse();
        return;
    }
    vec3 middle = LeafMiddle(l, 1.0);
    uint claim = LeafClaim(l);
    ivec2 texel = ClaimTexel(ClaimCell(middle));
    if (!OwnClaim(texelFetch(uLeafClaims, texel, 0), middle, claim)) {
        Collapse();
        return;
    }
    vKeep = Crowded(middle, claim) ? 0.0 : 1.0;
    gl_Position = ClaimPoint(texel, 0.0);
}
)";

static const char* kLeafKeepFs = R"(
flat in float vKeep;
layout(location = 0) out vec4 oKeep;
void main() {
    oKeep = vec4(vKeep);
}
)";

// Every plant writes the G-buffer like the game's opaque surfaces: no material maps, and the leaf's own normal, marked
// as grass's or, on walls, as a wall plant's
static const char* kGrassFs = R"(
in vec3 vColor;
in vec3 vNormal;
in float vFog;
uniform vec3 uFogColor;
uniform float uOnWall; // Plants on walls, lit as their wall is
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
    oSurfaceNormal = vec4(normalize(vNormal) * 0.5 + 0.5, uOnWall > 0.5 ? WALL_PLANT_NORMAL_ALPHA : GRASS_NORMAL_ALPHA);
    oRelief = vec4(0.0);
}
)";

} // namespace Fast::PostFxShaders
