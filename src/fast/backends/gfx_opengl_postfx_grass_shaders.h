#pragma once

// GLSL for post-fx plants: a top-down map of the ground the world drew, the grass and moss grown from it, and what
// every plant's shaders share

namespace Fast::PostFxShaders {

// The scene's floors from straight above, the highest where they overlap: where grass may grow, and at what height.
// Grass floors' heights (r), every floor's (g).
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
out vec4 oFloor;
void main() {
    float height = vWorld.y - uMapCenter.y;
    oFloor = vec4(vGrass > 0.5 ? height : uNoFloor, height, 0.0, 0.0);
}
)";

// Grass under the game's water grows at a density of its own. Follows kWaterBoxes.
static const char* kGrassWater = R"(
uniform float uUnderWaterDensity;

bool UnderWater(vec3 p) {
    return WaterAbove(p) >= 0;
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

// The color of a surface's two textures together, as the game's combiner mixes them: blended by a share, or multiplied
static const char* kTextureMix = R"(
uniform float uMultiplied;
uniform float uTexture0Alpha; // Multiplied by texture 0's alpha, not its color
uniform vec3 uTexture1Less;   // Taken off texture 1 before it is multiplied in

vec3 Texture0Color(vec4 t0) {
    return uTexture0Alpha > 0.5 ? t0.aaa : t0.rgb;
}

vec3 MixTextures(vec3 t0, vec3 t1, float share) {
    return uMultiplied > 0.5 ? t0 * max(t1 - uTexture1Less, vec3(0.0)) : mix(t0, t1, share);
}
)";

// The ground seen from straight above, around the camera, where it lies on a grass floor. Higher ground is nearer, so
// it hides what lies under it, but what stands well above the floor (a tree's branches, a bridge) is left out. The
// floor map holds only the highest floor, so ground on a floor under another, as on a ledge under a balcony, is found
// on the terrain map's layers of floors instead (needs kTerrainRead).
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
out vec3 vWorld;
void main() {
    vWorld = aPos;
    vUv0 = aUv;
    vUv1 = aUv1;
    vShade = aShade;
    vHeight = aPos.y - uMapCenter.y;
    gl_Position = vec4((aPos.xz - uMapCenter.xz) / uMapHalfSize, -vHeight / uMapDepthRange, 1.0);
}
)";

// Color: the lit ground's color, weighted by how grassy (rgb), and how much of the texel this surface covers (a).
// Data: height (r), how grassy (g), the share of clumps a growth map grows (b), and on solid ground whether its growth
// map says where plants grow (a). Kinds: the shares of the plants that are town grass (r) and moss (g), and how much of
// the texel this surface covers (a). Overlays blend their color, g and b and kinds over what is below them, so a dirt
// path drawn over a grass floor clears the grass under it. Without a growth map, the ground must lie on a grass floor,
// and its green texels are the grass (MultipliedGrassiness where the textures are multiplied). With one, any floor will
// do and the map says where grass grows; the ground's color is weighted by how green it is, a little even where it
// isn't, so that bare ground's own color is kept and the green around it outweighs it. Town grass and moss have colors
// of their own, so theirs is only the ground's light, unless moss takes its surface's color (uMossSurfaceColor). Some
// scenes grow moss instead of grass where there is no growth map (uUnmappedMoss), and with uUnmappedPlants off nothing
// grows there.
static const char* kGroundMapFs = R"(
in vec2 vUv0;
in vec2 vUv1;
in vec3 vShade;
in float vHeight;
in vec3 vWorld;
uniform sampler2D uGroundTex0;
uniform sampler2D uGroundTex1;
uniform sampler2D uGrowth0;
uniform sampler2D uGrowth1;
uniform float uHasTex1;
uniform vec2 uHasGrowth; // Texture 0's and 1's
uniform float uShare;
uniform vec3 uTint;
uniform float uOverlay;
uniform float uUnmappedPlants;
uniform float uUnmappedMoss;
uniform float uMossSurfaceColor;
uniform sampler2D uFloors;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oData;
layout(location = 2) out vec4 oKinds;

// How far the drawn ground may lie from the floor under it, which the game's collision only roughly follows
const float FLOOR_MATCH = 30.0;

// Whether a floor lies at the ground's height on any of the terrain map's texels around it, a grass floor unless the
// ground's growth map says what grows.
bool OnLowerFloor(bool grows) {
    if (uTerrainOn < 0.5) {
        return false;
    }
    ivec2 c = ivec2(floor(LayerCoord(vWorld.xz)));
    for (int k = 0; k < 4; k++) {
        ivec2 texel = c + ivec2(k & 1, k >> 1);
        vec4 layers = LayersAt(texel);
        for (int i = 0; i < TERRAIN_LAYERS; i++) {
            if (abs(vWorld.y - layers[i]) <= FLOOR_MATCH && (grows || LayerEdges(texel, i).z > 0.5)) {
                return true;
            }
        }
    }
    return false;
}

// How far the ground lies from the highest grass floor (x) and from the highest floor (y)
vec2 FloorDistances() {
    return abs(vHeight - texelFetch(uFloors, ivec2(gl_FragCoord.xy), 0).rg);
}

// Whether the ground is another floor's, just over a grass floor: a low stone slab's top, bare but hiding the grass
// under it
bool IsSlab(vec2 toFloors) {
    return toFloors.y < toFloors.x && toFloors.x <= FLOOR_MATCH;
}

// The terrain map's texels are coarse, so they only decide for ground off the highest floor: next to a grass floor they
// would grow grass past its edge
bool OnFloor(bool grows, vec2 toFloors) {
    if ((grows ? toFloors.y : toFloors.x) <= FLOOR_MATCH) {
        return true;
    }
    return toFloors.y > FLOOR_MATCH && OnLowerFloor(grows);
}

// On a floor the game calls grass, its green texels are the grass; dirt paths drawn over it lean red
float Grassiness(vec3 c) {
    return smoothstep(-0.005, 0.04, c.g - max(c.r, c.b));
}

// Multiplied textures are too dark together to tell how green they are, so texture 0 tells, or texture 1 where texture 0
// is a gray that only shades it
float MultipliedGrassiness(vec3 t0, vec3 t1) {
    float color = max(t0.r, max(t0.g, t0.b)) - min(t0.r, min(t0.g, t0.b));
    return max(Grassiness(t0), Grassiness(t1) * (1.0 - smoothstep(0.02, 0.06, color)));
}

// The plants' amount (x) and the shares of it that are town grass (y) and moss (z)
vec3 PlantGrowth(vec4 texel) {
    vec2 town = KindAmounts(texel, KIND_TOWN_GRASS);
    vec2 moss = KindAmounts(texel, KIND_MOSS);
    vec2 plants = KindAmounts(texel, KIND_LAWN) + town + moss;
    float total = plants.x + plants.y;
    vec2 shares = vec2(town.x + town.y, moss.x + moss.y) / max(total, 1e-6);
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
    vec2 toFloors = FloorDistances();
    if (!OnFloor(grows, toFloors)) {
        discard;
    }
    bool bare = !grows && (uUnmappedPlants < 0.5 || IsSlab(toFloors));
    vec4 t0 = texture(uGroundTex0, vUv0);
    vec4 t1 = uHasTex1 > 0.5 ? texture(uGroundTex1, vUv1) : t0;
    vec3 color0 = Texture0Color(t0);
    vec3 albedo = MixTextures(color0, t1.rgb, uShare) * uTint;
    bool overlay = uOverlay > 0.5;
    float cover = overlay ? t0.a : 1.0;
    vec3 growth = grows ? Growth() : vec3(0.0, 0.0, uUnmappedMoss);
    vec2 shares = growth.yz;
    float ownColors = shares.x + shares.y;
    float grass = uMultiplied > 0.5 && !grows ? MultipliedGrassiness(color0, t1.rgb) : Grassiness(albedo);
    if (bare) {
        grass = 0.0;
    }
    float weight = (grows ? mix(mix(GROWTH_COLOR_FLOOR, 1.0, grass), 1.0, ownColors) : grass) * cover;
    // Plants with colors of their own keep only the light: the tint the textures are multiplied by, and the shade
    float lightOnly = shares.x + (uMossSurfaceColor > 0.5 ? 0.0 : shares.y);
    vec3 surface = mix(albedo, uTint, lightOnly);
    oColor = vec4(surface * vShade * weight, cover);
    // An overlay's alpha is what it blends by; its own isn't kept
    oData = vec4(vHeight, weight, growth.x * cover, overlay ? cover : (grows ? 1.0 : 0.0));
    oKinds = vec4(shares * cover, 0.0, cover);
}
)";

// Where the ground drops away near each texel of the ground map, so grass rounds the corner over a wall's top: the way
// out over the drops within uCornerRadius, as a unit direction scaled by how near the nearest is (1 at its edge, 0 the
// radius away). A drop is ground lower by at least the radius and steeper than ground grows grass over the way to it.
// Ground rising in between, or none, ends the search that way. It looks out uCornerSteps steps of uCornerStride texels.
static const char* kGrassCornerFs = R"(
uniform sampler2D uGroundData;
uniform float uTexelWorld;
uniform float uCornerRadius;
uniform int uCornerSteps;
uniform int uCornerStride;
layout(location = 0) out vec4 oCorner;

const int DIRECTIONS = 8;
const vec2 DIRECTION[DIRECTIONS] = vec2[DIRECTIONS](vec2(1.0, 0.0), vec2(0.7071068, 0.7071068), vec2(0.0, 1.0),
                                                    vec2(-0.7071068, 0.7071068), vec2(-1.0, 0.0),
                                                    vec2(-0.7071068, -0.7071068), vec2(0.0, -1.0),
                                                    vec2(0.7071068, -0.7071068));
// About 60 degrees, the steepest ground grass grows on
const float STEEPEST_SLOPE = 1.7;

void main() {
    ivec2 texel = ivec2(gl_FragCoord.xy);
    float height = texelFetch(uGroundData, texel, 0).r;
    ivec2 last = textureSize(uGroundData, 0) - 1;
    vec2 lean = vec2(0.0);
    float nearest = 0.0;
    for (int i = 0; i < DIRECTIONS && height >= NO_GROUND; i++) {
        vec2 dir = DIRECTION[i];
        for (int step = 1; step <= uCornerSteps; step++) {
            ivec2 at = texel + ivec2(round(dir * float(step * uCornerStride)));
            if (any(lessThan(at, ivec2(0))) || any(greaterThan(at, last))) {
                break;
            }
            float other = texelFetch(uGroundData, at, 0).r;
            if (other < NO_GROUND || other > height + uCornerRadius) {
                break;
            }
            float dist = length(vec2(at - texel)) * uTexelWorld;
            if (height - other > max(uCornerRadius, dist * STEEPEST_SLOPE)) {
                float near = clamp(1.0 - (dist - 0.5 * uTexelWorld) / uCornerRadius, 0.0, 1.0);
                lean += dir * near;
                nearest = max(nearest, near);
                break;
            }
        }
    }
    oCorner = vec4(length(lean) > 1e-4 ? normalize(lean) * nearest : vec2(0.0), 0.0, 0.0);
}
)";

// Plants are triangle strips generated from the vertex id: leaves (blades of grass or of moss) each a strip zigzagging
// up BLADE_ROWS rows to a point, joined into one strip by repeating each leaf's first and last vertex (BLADE_VERTS in
// all). BLADE_ROWS, BLADE_VERTS, TILES_PER_DRAW, NO_GROUND, THIN_REACH, THIN_GROWTH, FAR_BLADES and FEWER_BLADES come
// from the backend, as does moss's code in growth maps (MOSS_KIND). Every plant's vertex shader starts with this: the
// view, the outputs the plants' fragment shader takes, the wind and the leaves' shared shape.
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
flat out float vAsGround; // A plant on a wall shadowed as the ground's grass is, near the wall's top

// Set before emitting a plant's vertices on a wall to shadow them as the ground's grass is
bool gAsGround = false;

const int BLADE_POINTS = BLADE_VERTS - 2; // Without the repeated ends
const float GOLDEN_ANGLE = 2.39996;
// What a clump grows
const int PLANT_LAWN = 0;
const int PLANT_TOWN_GRASS = 1;
const int PLANT_MOSS = 2;

// Town grass's blades, half one tone and half the other, lit as the ground under them is; vine leaves take them too
const vec3 TOWN_GRASS_TONES[2] = vec3[2](vec3(105.0, 129.0, 38.0) / 255.0, vec3(129.0, 137.0, 57.0) / 255.0);

// How far the air leans a plant's tip where it grows, as a share of its height (kAirRead)
vec3 Wind(vec3 base) {
    vec2 bend = AirAt(base.xz).bend;
    return vec3(bend.x, 0.0, bend.y);
}

// Two directions along a surface, square to its normal and each other
void SurfaceFrame(vec3 n, out vec3 tangent1, out vec3 tangent2) {
    tangent1 = normalize(cross(abs(n.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), n));
    tangent2 = cross(n, tangent1);
}

void Collapse() {
    gl_Position = vec4(0.0, 0.0, -2.0, 1.0);
    vColor = vec3(0.0);
    vNormal = vec3(0.0, 1.0, 0.0);
    vFog = 0.0;
    vAsGround = 0.0;
}

// This vertex's place along its leaf's strip, 0 to BLADE_POINTS - 1
int LeafPoint() {
    return clamp(gl_VertexID % BLADE_VERTS - 1, 0, BLADE_POINTS - 1);
}

// This vertex's row up its leaf (x, root to tip) and its side across it (y, 0 at the point)
vec2 LeafVertex() {
    int k = LeafPoint();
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
    vAsGround = gAsGround ? 1.0 : 0.0;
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

// Reading the ground map: the ground under a point and the plants it grows
static const char* kGroundMapRead = R"(
uniform sampler2D uGroundColor;
uniform sampler2D uGroundData;
uniform sampler2D uGroundKinds;
uniform vec3 uMapCenter;
uniform float uMapHalfSize;

// A neighbouring texel this many texels' width higher or lower is a step, which the ground's slope ignores
const float MAX_SLOPE_STEP = 8.0;
// Grass on such ground that isn't green itself takes the color of the green around it: map texels on rings this many
// texels out
const float NEAR_RINGS[2] = float[2](3.0, 7.0);
const int NEAR_RING_TAPS = 8;

// The ground under a point, as the ground map has it, and how it grows plants
struct Ground {
    ivec2 texel;
    vec4 data;
    vec4 kinds;
    bool mapped;    // A growth map says where plants grow on it
    float fill;     // How fully it grows them
    float chance;   // The share of clumps that grow
    float fullness; // How large they grow
};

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

// Plants on the ground map: on ground with a growth map, its amount is the share of clumps that grow. Clumps lie on a
// grid of cells fixed in the world, uClumpVerts / BLADE_VERTS leaves a clump and uInstanceClumps clumps an instance,
// over tiles of uTileCells by uTileCells cells, every uCellStride'th cell of the grid.
static const char* kGroundPlantsVs = R"(
uniform vec2 uTiles[TILES_PER_DRAW];
uniform float uCell;
uniform int uTileCells;
uniform int uCellStride;
uniform int uClumpVerts;
uniform int uInstanceClumps;
uniform float uLargeKeep; // Drawing large clumps on their own grid: the share of its cells that grow one, else 0

struct Clump {
    vec2 cellKey;
    vec4 hash;
    vec2 root;
    bool large;  // Grows on its own, larger and fuller than the clumps around it
    bool inTile; // Its cell's origin lies in its tile: a tile's last cells may only fill out its count
};

// The clump's cell, counted on from the first cell of the world's grid the stride draws in its tile, and where in the
// cell it roots. A cell is the same clump whichever stride draws it.
Clump ClumpAt(int index) {
    int cellsPerTile = uTileCells * uTileCells;
    int cellIndex = index % cellsPerTile;
    vec2 tile = uTiles[index / cellsPerTile];
    float stride = float(uCellStride);
    vec2 first = ceil(tile / (uCell * stride) - 0.001) * stride;
    Clump c;
    c.cellKey = first + vec2(cellIndex % uTileCells, cellIndex / uTileCells) * stride;
    vec2 cellOrigin = c.cellKey * uCell;
    c.inTile = all(lessThan(cellOrigin, tile + TILE_SIZE - 0.001));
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

// Each clump is one kind, rolled against the kinds' shares of the ground under it
int ClumpKind(Clump clump, Ground ground) {
    float roll = Hash4(clump.cellKey + 53.1).x;
    vec2 upTo = vec2(ground.kinds.g, ground.kinds.g + ground.kinds.r);
    return roll < upTo.x ? PLANT_MOSS : (roll < upTo.y ? PLANT_TOWN_GRASS : PLANT_LAWN);
}

vec3 GroundPoint(Clump clump, Ground ground) {
    return vec3(clump.root.x, uMapCenter.y + ground.data.r, clump.root.y);
}
)";

// Blades of grass, on the ground or on walls: each grows from its start out along its surface's normal, turned down
// as far as it droops, leaning and carried by the wind toward its bend. Grass droops the more the steeper it grows,
// and near a wall's top edge it grows along a normal turned part way around the corner, so the ground's grass and
// the wall's meet halfway.
static const char* kGrassBladeVs = R"(
uniform float uDroop;
uniform float uCornerRadius;
uniform float uHeight;
uniform float uWidth;
uniform int uBlades;
uniform float uTaper;
uniform float uSizeVariation;
uniform float uPatchSize;
uniform float uWind;

// How far a blade's tip leans out, as a share of its length: standing up, as a lawn does
const vec2 BLADE_LEAN = vec2(0.16, 0.45);
// How far its normal turns at a corner's edge, from either side: half a right angle
const float CORNER_TURN = 0.7854;
// Grass droops from none where its normal stands this far from straight up (1 - its height) to all of uDroop on walls
const vec2 DROOP_STEEPNESS = vec2(0.1, 1.0);

struct GrassBlade {
    vec3 start;
    vec3 normal;   // The way it grows from its start: its surface's
    vec3 down;     // The way it droops toward, square to its normal
    float droop;   // Radians it turns toward down over its length
    vec3 bend;     // How far its tip is carried off straight, as a share of its length
    vec3 across;
    float len;
    float width;
    vec4 hash;
};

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

// How far a blade's tip is carried off upright, as a share of its length: its own lean, and the wind in slow gusts
// across the field and a faster flutter
vec3 Bend(vec3 base, vec3 outward, float lean) {
    return outward * lean + Wind(base) * uWind;
}

// A blade's length, width and start, from its hash and its clump's size: it starts out from the clump's root along
// outward, and lies across it along side, twisted toward up (its surface's normal)
void ShapeBlade(inout GrassBlade b, vec3 root, float clumpScale, vec3 outward, vec3 side, vec3 up) {
    b.len = clumpScale * (0.55 + 0.6 * b.hash.x);
    b.width = b.len * (0.09 + 0.06 * b.hash.y) * uWidth;
    float twist = (b.hash.w - 0.5) * 1.6;
    b.across = normalize(side * cos(twist) + up * sin(twist) * 0.3);
    b.start = root + outward * clumpScale * 0.35 * sqrt(b.hash.y);
}

// A normal turned toward a direction square to it, by a share of CORNER_TURN
vec3 TurnToward(vec3 normal, vec3 toward, float share) {
    float angle = share * CORNER_TURN;
    return normalize(normal * cos(angle) + toward * sin(angle));
}

// The blade grows out along a normal, drooping the steeper it is: turning toward down, at most until it lies square to
// the normal
void GrowAlong(inout GrassBlade b, vec3 normal) {
    b.normal = normal;
    vec3 down = vec3(0.0, -1.0, 0.0) + normal * normal.y;
    b.down = length(down) > 1e-3 ? normalize(down) : vec3(0.0);
    float steepness = smoothstep(DROOP_STEEPNESS.x, DROOP_STEEPNESS.y, 1.0 - normal.y);
    b.droop = uDroop * steepness * min(acos(clamp(-normal.y, -1.0, 1.0)), 1.5708);
}

// Where a blade lies this far along its curve from its start, and the way it runs there: an arc that turns from its
// normal toward down by its droop over its length
vec3 BladeArc(GrassBlade b, float along, out vec3 dir) {
    float curve = b.droop / max(b.len, 1e-3);
    float turn = curve * along;
    dir = b.normal * cos(turn) + b.down * sin(turn);
    if (curve < 1e-4) {
        return b.normal * along;
    }
    return (b.normal * sin(turn) + b.down * (1.0 - cos(turn))) / curve;
}

// The blade's strip, broad at the base and narrowing to a point: the higher the taper, the sooner. Blades lighten
// toward their tips, some yellowing there. Their normals lean surfaceShare of the way to their surface's.
void EmitGrassBlade(GrassBlade b, vec3 color, vec3 surfaceNormal, float surfaceShare) {
    vec2 leaf = LeafVertex();
    float t = leaf.x, side = leaf.y;
    float up = 1.0 - 0.45 * min(length(b.bend), 1.5) * t;
    vec3 dir;
    vec3 pos = b.start + BladeArc(b, b.len * t * up, dir) + b.bend * b.len * t * t;
    pos += b.across * side * b.width * (1.0 - pow(t, 2.0 / uTaper)) * 0.5;
    vec3 tangent = normalize(dir * up + b.bend * 2.0 * t + 1e-4);
    float shade = mix(0.78, 1.15, t) * (0.9 + 0.2 * b.hash.x);
    vec3 tipTint = mix(vec3(1.0), vec3(1.12, 1.06, 0.72), t * t * b.hash.z);
    Emit(pos, color * shade * tipTint, LeafNormal(b.across, tangent, side, pos, surfaceNormal, surfaceShare));
}

// Town grass's blades are half one of its tones and half the other, in the light given
vec3 TownGrassColor(vec3 light, vec4 bladeHash) {
    return light * TOWN_GRASS_TONES[int(Hash4(bladeHash.xy * 31.7).x < 0.5)];
}
)";

// Blades of grass in clumps on the ground
static const char* kGrassVsMain = R"(
uniform float uLargeSize;
uniform vec3 uPlayerPos;
uniform sampler2D uCorners;
uniform float uHasCorners; // Grass rounds the tops of walls, with grass on walls

// The player's body, as the game's collision cylinder has it: blades whose tips would stand inside it lean out just
// far enough to clear it, by no more than PUSH_MAX of their length, and blades this far above or below are left alone
const float PLAYER_RADIUS = 12.0;
const float PUSH_HEIGHT = 40.0;
const float PUSH_MAX = 0.8;

// How much further the player's legs carry a blade's tip, for one that would otherwise stand inside them
vec3 PlayerPush(vec3 start, float len, vec3 bend, vec3 outward) {
    vec2 away = start.xz + bend.xz * len - uPlayerPos.xz;
    float dist = length(away);
    float inside = max(PLAYER_RADIUS - dist, 0.0) * step(abs(start.y - uPlayerPos.y), PUSH_HEIGHT);
    // A tip right at the player's middle leans the way it already does
    vec2 awayDir = dist > 1e-3 ? away / dist : outward.xz;
    return vec3(awayDir.x, 0.0, awayDir.y) * min(inside / max(len, 1e-3), PUSH_MAX);
}

// The way the ground drops away near a texel, scaled by how near (kGrassCornerFs)
vec2 CornerLean(ivec2 texel) {
    return uHasCorners > 0.5 ? texelFetch(uCorners, texel, 0).rg : vec2(0.0);
}

void main() {
    Clump clump = ThisClump();
    int blade = ThisLeaf();
    float dist = distance(clump.root, uEye.xz);
    float reachFade = ThinScale(ClumpLevel(clump), dist);
    Ground ground;
    bool found = GroundUnder(clump.root, ground);
    int kind = ClumpKind(clump, ground);
    // Large clumps grow wherever the ground is grassy, however sparse the grass around them, thinned under water as
    // much as the small ones are. The large clumps' own grid grows nothing else. Moss draws in a pass of its own.
    vec3 base = GroundPoint(clump, ground);
    float density = UnderWater(base) ? uUnderWaterDensity : uDensity;
    bool grows = clump.large ? ground.fill >= 0.5 && clump.hash.z < (density >= uDensity ? 1.0 : density / uDensity)
                             : uLargeKeep == 0.0 && clump.hash.z < density * ground.chance;
    if (!found || !clump.inTile || !grows || kind == PLANT_MOSS || reachFade <= 0.0 ||
        blade >= BladeCount(dist, clump.large)) {
        Collapse();
        return;
    }
    vec2 corner = CornerLean(ground.texel);
    float nearEdge = length(corner);
    vec3 normal = GroundNormal(ground);
    if (nearEdge > 0.0) {
        normal = TurnToward(normal, vec3(corner.x, 0.0, corner.y) / nearEdge, nearEdge);
    }
    // Weighted by how grassy, so dividing it out leaves the grass's own color, or town grass's light
    vec3 groundColor = GroundColor(ground);

    GrassBlade b;
    b.hash = Hash4(clump.cellKey * 1.37 + float(blade) * 17.13);
    float clumpScale = uHeight * (0.65 + 0.7 * clump.hash.w) * PatchScale(clump.root) *
                       (clump.large ? uLargeSize : 1.0) * ground.fullness * reachFade;
    float angle = float(blade) * GOLDEN_ANGLE + clump.hash.x * 6.2832;
    vec3 outward = vec3(cos(angle), 0.0, sin(angle));
    ShapeBlade(b, base, clumpScale, outward, vec3(-outward.z, 0.0, outward.x), vec3(0.0, 1.0, 0.0));
    GrowAlong(b, normal);
    b.bend = Bend(base, outward, mix(BLADE_LEAN.x, BLADE_LEAN.y, b.hash.z));
    b.bend += PlayerPush(b.start, b.len, b.bend, outward);
    vec3 color = kind == PLANT_TOWN_GRASS ? TownGrassColor(groundColor, b.hash) : groundColor;
    EmitGrassBlade(b, color, normal, 0.8);
}
)";

// Moss grows in clumps. Spots on a grid of cells an average clump across, each set off from its cell's middle, grow a
// clump at a chance, the one at which the clumps cover the share of the surface it gives (ClumpChance); a plant grows
// where it lies in any clump, so clumps that touch grow as one. Each clump has a shape of its own: oblong some way, its
// outline wavering in and out. As the chance nears 1 every spot also grows a round clump that swells to fill the gaps,
// so a surface that grows moss fully is covered. A spot grows its clump at chances above its hash's w, so where a point
// lies in the clumps is the lowest chances at which it does. Measured in cells: clumps reach out at most CLUMP_FILL,
// nearer than any spot more than a cell away.
static const char* kMossClumps = R"(
uniform float uMossClumpSpan; // World units across an average clump

const float CLUMP_JITTER = 0.3;
const vec2 CLUMP_RADII = vec2(0.4, 0.6);
const float CLUMP_LONGEST = 2.2; // How many times longer than wide the most oblong clumps grow
const vec2 CLUMP_LOBES = vec2(0.08, 0.07); // How far the outline wavers in and out, three times and five times around
const vec2 CLUMP_FILLING = vec2(0.6, 1.0); // The chance over which the round clumps swell...
const float CLUMP_FILL = 1.2;               // ...to this radius
// The furthest a shaped clump reaches from its spot
const float CLUMP_FURTHEST = CLUMP_RADII.y * sqrt(CLUMP_LONGEST) * (1.0 + 1.415 * (CLUMP_LOBES.x + CLUMP_LOBES.y));
// Plants this far in from a clump's edge, as a share of its size, grow full; nearer the edge they shrink (MossGrowth).
// A fully covered surface has no edge.
const float CLUMP_RIM = 0.35;

// How far its outline wavers out at a direction from its middle, given as the cosine and sine of its angle: three
// lobes and five, each of a strength and turn of its own (waves, as cosine and sine parts, from -1 to 1)
float ClumpOutline(vec2 dir, vec4 waves) {
    float c = dir.x, s = dir.y;
    vec2 three = vec2(c * (4.0 * c * c - 3.0), s * (3.0 - 4.0 * s * s));
    vec2 five = vec2(c * (16.0 * c * c * c * c - 20.0 * c * c + 5.0), s * (16.0 * s * s * s * s - 20.0 * s * s + 5.0));
    return 1.0 + CLUMP_LOBES.x * dot(three, waves.xy) + CLUMP_LOBES.y * dot(five, waves.zw);
}

// How far a point this far off a spot lies into the spot's shaped clump, as a share of the way from its edge to its
// middle: below 0 outside it. The spot's hash picks its shape: which way it is oblong and how much, its size, and
// its outline's lobes.
float ClumpShapeDepth(vec2 offset, vec4 h) {
    vec4 g = fract(h.zwxy * vec4(17.13, 31.71, 23.37, 13.91) + h.wxyz * 7.3);
    vec4 waves = fract(g.yxwz * vec4(11.3, 19.7, 29.1, 37.9) + h.xzyw) * 2.0 - 1.0;
    vec2 axis = vec2(cos(h.z * 6.2832), sin(h.z * 6.2832));
    float stretch = sqrt(mix(1.0, CLUMP_LONGEST, g.x));
    vec2 local = vec2(dot(offset, axis), dot(offset, vec2(-axis.y, axis.x))) * vec2(1.0 / stretch, stretch);
    float dist = length(local);
    float outline = ClumpOutline(local / max(dist, 1e-4), waves);
    return 1.0 - dist / (mix(CLUMP_RADII.x, CLUMP_RADII.y, g.y) * outline);
}

// The lowest chance at which a spot's round clump reaches out this far, as a share of CLUMP_FILL: the smoothstep it
// swells by, turned around. 2 for never.
float FillChance(float reach) {
    if (reach >= 1.0) {
        return 2.0;
    }
    return mix(CLUMP_FILLING.x, CLUMP_FILLING.y, 0.5 - sin(asin(1.0 - 2.0 * reach) / 3.0));
}

// Where a point lies in the clumps: the lowest chance at which it lies in one (x), and at which it lies deep enough in
// one to grow full (y), and how far into the rim it lies in the shaped clump it grows in first (z, 0 to 1)
vec3 MossClumpChances(vec2 at) {
    vec2 p = at / uMossClumpSpan;
    vec2 home = floor(p);
    vec3 chances = vec3(2.0, 2.0, 0.0);
    for (int i = 0; i < 9; i++) {
        vec2 cell = home + vec2(i % 3 - 1, i / 3 - 1);
        vec4 h = Hash4(cell + 0.37);
        vec2 offset = p - (cell + 0.5 + (h.xy - 0.5) * 2.0 * CLUMP_JITTER);
        float dist = length(offset);
        if (dist >= max(CLUMP_FURTHEST, CLUMP_FILL)) {
            continue;
        }
        float shaped = dist < CLUMP_FURTHEST ? ClumpShapeDepth(offset, h) : -1.0;
        float grows = max(h.w, shaped > 0.0 ? 0.0 : FillChance(dist / CLUMP_FILL));
        float full = max(h.w, shaped >= CLUMP_RIM ? 0.0 : FillChance(dist / (CLUMP_FILL * (1.0 - CLUMP_RIM))));
        if (grows < chances.x) {
            chances.xz = vec2(grows, clamp(shaped / CLUMP_RIM, 0.0, 1.0));
        }
        chances.y = min(chances.y, full);
    }
    return chances;
}
)";

// A square of the clump map: for each cell from uOrigin on (on a grid uCell apart), one texel at its cell modulo the
// square's uSize, where the cell's plant's root lies in the clumps, or where its middle does
static const char* kMossClumpMapFs = R"(
uniform vec2 uOrigin;
uniform float uSize;
uniform float uCell;
uniform float uSquare; // Which square, along the map
uniform float uAtRoots;
layout(location = 0) out vec4 oChances;
void main() {
    vec2 texel = floor(gl_FragCoord.xy) - vec2(uSquare * uSize, 0.0);
    vec2 cellKey = uOrigin + mod(texel - uOrigin, uSize);
    vec2 within = uAtRoots > 0.5 ? Hash4(cellKey).xy : vec2(0.5);
    oChances = vec4(min(MossClumpChances((cellKey + within) * uCell), 1.0), 0.0);
}
)";

// Where moss's plants lie in their clumps, from the clump map's squares (as MossClumpSquare orders them), each holding
// the cells from its origin on, at each cell modulo its size
static const char* kMossClumpMapRead = R"(
uniform sampler2D uMossClumps;
uniform vec2 uMossClumpOrigins[MOSS_CLUMP_SQUARES];
uniform float uMossClumpCell; // World units between the cells

// The lowest chances at which a cell's plant grows in its clumps, as MossClumpChances gives them; false where the
// square doesn't hold the cell
bool MossClumpCell(int square, vec2 cellKey, out vec3 chances) {
    float size = float(textureSize(uMossClumps, 0).y);
    vec2 along = cellKey - uMossClumpOrigins[square];
    bool held = all(greaterThanEqual(along, vec2(0.0))) && all(lessThan(along, vec2(size)));
    ivec2 texel = ivec2(mod(cellKey, size)) + ivec2(square * int(size), 0);
    chances = held ? texelFetch(uMossClumps, texel, 0).rgb : vec3(1.0);
    return held;
}
)";

// Moss: short blades standing off whatever surface it grows from, a few to a clump, fanning out from it and swaying in
// the wind. Each is narrow at its base and widens to an end split in two flat tips. Its strip runs over its outline,
// along and across it as shares of its length: the left tip's outer and inner corners, the base's left side, the notch
// between the tips, the base's right side, then the right tip's inner and outer corners.
static const char* kMossVs = R"(
uniform vec2 uMoss; // Coverage and size
uniform float uMossWind;
uniform float uMossSurfaceColor;

// Plants near a clump's edge shrink to this
const float CLUMP_RIM_SIZE = 0.55;
// The share of a surface covered over which the rims grow full too, as the gaps between clumps close
const vec2 CLUMP_CLOSING = vec2(0.5, 1.0);
// The chance at which the clumps cover a share of a surface, at shares 0, 0.1, ... 1: measured by simulating
// MossClumpChances over many cells, so it needs measuring again when the clumps change
const float CLUMP_CHANCE_FOR_SHARE[11] = float[](0.0, 0.129, 0.26, 0.4, 0.543, 0.69, 0.77, 0.79, 0.807, 0.829, 0.918);

float ClumpChance(float share) {
    float at = clamp(share, 0.0, 1.0) * 10.0;
    int i = min(int(at), 9);
    return mix(CLUMP_CHANCE_FOR_SHARE[i], CLUMP_CHANCE_FOR_SHARE[i + 1], at - float(i));
}

const vec2 MOSS_SHAPE[7] = vec2[7](vec2(0.95, -0.28), vec2(1.0, -0.07), vec2(0.0, -0.05), vec2(0.72, 0.0),
                                   vec2(0.0, 0.05), vec2(1.0, 0.07), vec2(0.95, 0.28));
const int MOSS_NOTCH = 3;
// How far blades lean off the surface's normal, in radians, and how far they twist about themselves
const vec2 MOSS_LEAN = vec2(0.25, 0.7);
const float MOSS_TWIST = 1.2;
// The greens of Great Bay Coast's grass, its light and its middle, half the blades one and half the other, lit as the
// surface under them is. Blades darken toward their base and lean yellow toward their tips. Moss that takes its
// surface's color (uMossSurfaceColor, its color then given with the light) keeps only the greens' brightnesses, and its
// tips lighten without yellowing.
const vec3 MOSS_TONES[2] = vec3[2](vec3(90.0, 110.0, 54.0) / 255.0, vec3(63.0, 81.0, 31.0) / 255.0);
const float MOSS_SURFACE_TONES[2] = float[2](1.0, 0.72);
const float MOSS_BASE_SHADE = 0.6;
const vec3 MOSS_TIP_TINT = vec3(1.15, 1.1, 0.75);
const vec3 MOSS_SURFACE_TIP_TINT = vec3(1.1);

void MossBlade(vec3 root, vec3 n, vec3 light, vec2 seed, vec4 clumpHash, int blade, float size) {
    vec4 h = Hash4(seed * 1.37 + float(blade) * 17.13);
    vec4 r = Hash4(h.xy * 7.1 + 3.3);
    vec3 tangent1, tangent2;
    SurfaceFrame(n, tangent1, tangent2);
    float angle = float(blade) * GOLDEN_ANGLE + clumpHash.x * 6.2832;
    vec3 outward = cos(angle) * tangent1 + sin(angle) * tangent2;
    float lean = mix(MOSS_LEAN.x, MOSS_LEAN.y, h.z);
    vec3 dir = n * cos(lean) + outward * sin(lean);
    vec3 level = cross(n, outward);
    float twist = (h.w - 0.5) * MOSS_TWIST;
    vec3 across = normalize(level * cos(twist) + cross(dir, level) * sin(twist));
    float len = size * (0.7 + 0.6 * h.x);
    vec3 start = root + outward * size * 0.3 * sqrt(h.y);

    // Each blade is a little wider or narrower, its notch deeper or shallower
    int point = LeafPoint();
    vec2 shape = MOSS_SHAPE[point];
    shape.x = point == MOSS_NOTCH ? mix(0.62, 0.82, r.x) : shape.x;
    shape.y *= 0.8 + 0.5 * r.y;
    // The wind sways it along its surface, never into it
    vec3 bend = Wind(root) * uMossWind;
    bend -= n * dot(bend, n);
    vec3 pos = start + (dir * shape.x + bend * shape.x * shape.x) * len + across * shape.y * len;
    vec3 tangent = normalize(dir + bend * 2.0 * shape.x);

    float shade = mix(MOSS_BASE_SHADE, 1.0, shape.x) * (0.9 + 0.2 * h.x);
    bool surfaceColor = uMossSurfaceColor > 0.5;
    int toneIndex = int(r.z < 0.5);
    vec3 tone = surfaceColor ? vec3(MOSS_SURFACE_TONES[toneIndex]) : MOSS_TONES[toneIndex];
    vec3 tint = mix(vec3(1.0), surfaceColor ? MOSS_SURFACE_TIP_TINT : MOSS_TIP_TINT, shape.x * shape.x);
    float side = clamp(shape.y / MOSS_SHAPE[BLADE_POINTS - 1].y, -1.0, 1.0);
    Emit(pos, light * tone * tint * shade, LeafNormal(across, tangent, side, pos, n, 0.4));
}

// Whether a plant grows, where its clumps let it grow at the lowest chances in clumpChances (as MossClumpChances gives
// them) and the surface gives moss this share and fullness, and how large
void MossGrowth(vec3 clumpChances, float share, float fullness, out bool grows, out float size) {
    share *= uMoss.x;
    float clumpChance = ClumpChance(share);
    grows = clumpChance > clumpChances.x || share >= 1.0;
    float full = clumpChance > clumpChances.y ? 1.0 : smoothstep(0.0, 1.0, clumpChances.z);
    full = max(full, smoothstep(CLUMP_CLOSING.x, CLUMP_CLOSING.y, share));
    size = uMoss.y * fullness * mix(CLUMP_RIM_SIZE, 1.0, full);
}
)";

// Moss on the ground map: the plants its share gives it, in their clumps; none grow in cells the clump map doesn't hold
static const char* kGroundMossVsMain = R"(
void main() {
    Clump clump = ThisClump();
    float reachFade = ThinScale(ClumpLevel(clump), distance(clump.root, uEye.xz));
    Ground ground;
    bool found = GroundUnder(clump.root, ground);
    vec3 chances;
    if (!found || !clump.inTile || ClumpKind(clump, ground) != PLANT_MOSS || reachFade <= 0.0 ||
        !MossClumpCell(MOSS_CLUMP_GROUND, clump.cellKey, chances)) {
        Collapse();
        return;
    }
    bool grows;
    float size;
    MossGrowth(chances, ground.chance, ground.fullness, grows, size);
    if (!grows) {
        Collapse();
        return;
    }
    MossBlade(GroundPoint(clump, ground), GroundNormal(ground), GroundColor(ground), clump.cellKey, clump.hash,
              ThisLeaf(), size * reachFade);
}
)";

// Every plant writes the G-buffer like the game's opaque surfaces: no material maps, and the leaf's own normal, marked
// as grass's or, on walls, as a wall plant's
static const char* kGrassFs = R"(
in vec3 vColor;
in vec3 vNormal;
in float vFog;
flat in float vAsGround;
uniform vec3 uFogColor;
uniform float uOnWall; // Plants on walls, lit as their wall is, but for those shadowed as the ground's grass
uniform float uFogOn;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oNormal;
layout(location = 2) out vec4 oMaterial;
layout(location = 3) out vec4 oSurfaceNormal;
layout(location = 4) out vec4 oRelief;
layout(location = 5) out vec4 oMotion; // Plants stay where they grow
void main() {
    vec3 color = mix(vColor, uFogColor, vFog * uFogOn);
    oColor = vec4(color, 1.0);
    oNormal = vec4(0.0);
    oMaterial = vec4(0.0);
    // The marker tells the lighting the normal already faces the right way, which it can't tell from depth on blades
    oSurfaceNormal = vec4(normalize(vNormal) * 0.5 + 0.5, uOnWall > 0.5 && vAsGround < 0.5 ? WALL_PLANT_NORMAL_ALPHA : GRASS_NORMAL_ALPHA);
    oRelief = vec4(0.0);
    oMotion = vec4(0.0);
}
)";

} // namespace Fast::PostFxShaders
