#pragma once

// GLSL for post-fx plants on walls: moss, and ivy with the maps that keep its leaves apart. Each builds on the
// plants' shared code in gfx_opengl_postfx_grass_shaders.h, and the vines' VINE_ROWS, VINE_STEMS, VINE_MAIN_LEAVES,
// VINE_BRANCH_LEAVES, IVY_LEAF_VERTS, LEAF_CLAIMS_SIZE and PLANT_TRIS_WIDTH come from the backend.

namespace Fast::PostFxShaders {

// Plants on walls whose growth maps grow them, and flowers on the ground, which are placed as they are. A moss instance
// draws uInstanceClumps of a triangle's clumps, spread evenly over it, starting from its first and taking every step'th
// (aClumps: triangle, first, count, step); a vine instance draws one plant the backend chose (aClumps: its triangle, or
// -1 - it for a plant hanging from its spot, then as float bits where on the triangle the spot is and the height the
// plant's stem ends at, its root or its tip). The triangles' corners come in uPlantTris, three texels each: x y z u0,
// v0 u1 v1 and the lit shade, then the rest of it.
static const char* kPlacedPlantsVs = R"(
layout(location = 0) in ivec4 aClumps;
uniform sampler2D uPlantTris;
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
uniform float uSurfaceLit;

// Spread over the triangle as evenly as an R2 sequence lays points
const vec2 R2_STEP = vec2(0.7548776662, 0.5698402910);

struct Corner {
    vec3 pos;
    vec2 uv0;
    vec2 uv1;
    vec3 shade;
};

// Where a clump grows on its triangle
struct PlantSpot {
    vec3 root;
    vec3 normal;
    vec3 light;        // The light plants there take, tinted
    vec3 surfaceLight; // ...before the tint
    vec2 uv0;
    vec2 uv1;
    vec2 seed;
    vec4 hash;
    float top; // Its triangle's highest
};

vec4 TriangleTexel(int index) {
    return texelFetch(uPlantTris, ivec2(index % PLANT_TRIS_WIDTH, index / PLANT_TRIS_WIDTH), 0);
}

Corner CornerAt(int index) {
    vec4 a = TriangleTexel(index * 3), b = TriangleTexel(index * 3 + 1), c = TriangleTexel(index * 3 + 2);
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
vec3 SurfaceLight(vec3 shade) {
    return uSurfaceLit > 0.5 ? min(uAmbientColor + uLightColor * max(uLightDir.y, 0.0), vec3(1.0)) : shade;
}

// The spot at a share of the way along the triangle's second and third sides
PlantSpot SpotOn(Corner a, Corner b, Corner c, vec2 at, vec2 seed) {
    PlantSpot spot;
    vec3 w = vec3(1.0 - at.x - at.y, at);
    spot.root = a.pos * w.x + b.pos * w.y + c.pos * w.z;
    // Front faces turn counter-clockwise
    spot.normal = normalize(cross(b.pos - a.pos, c.pos - a.pos));
    spot.surfaceLight = SurfaceLight(a.shade * w.x + b.shade * w.y + c.shade * w.z);
    spot.light = spot.surfaceLight * uTint;
    spot.uv0 = a.uv0 * w.x + b.uv0 * w.y + c.uv0 * w.z;
    spot.uv1 = a.uv1 * w.x + b.uv1 * w.y + c.uv1 * w.z;
    spot.seed = seed;
    spot.hash = Hash4(seed);
    spot.top = max(a.pos.y, max(b.pos.y, c.pos.y));
    return spot;
}

void TriangleCorners(int tri, out Corner a, out Corner b, out Corner c) {
    a = CornerAt(tri * 3);
    b = CornerAt(tri * 3 + 1);
    c = CornerAt(tri * 3 + 2);
}

// This vertex's clump on its triangle, false past the triangle's last
bool ThisPlantSpot(out PlantSpot spot, out int clump) {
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

// Every clump grows out to the first share of the reach, every second to the second, every fourth to the reach
int PlacedClumpLevel(int clump) {
    return (clump & 3) == 0 ? 2 : ((clump & 1) == 0 ? 1 : 0);
}

// The amount of a kind its growth maps give a spot, mixed as the textures are. A texture without a map takes the
// other's.
float WallAmount(PlantSpot spot, int kind) {
    float m0 = uHasGrowth.x > 0.5 ? CombinedAmount(KindAmounts(textureLod(uGrowth0, spot.uv0, 0.0), kind)) : 0.0;
    float m1 = uHasGrowth.y > 0.5 ? CombinedAmount(KindAmounts(textureLod(uGrowth1, spot.uv1, 0.0), kind)) : 0.0;
    if (uHasGrowth.x > 0.5 && uHasGrowth.y > 0.5) {
        return mix(m0, m1, uShare);
    }
    return uHasGrowth.x > 0.5 ? m0 : m1;
}
)";

// The colors of walls under plants that take them (grass, and moss that takes its surface's color), from the textures
// their batches bind
static const char* kWallColorVs = R"(
uniform sampler2D uGroundTex0;
uniform sampler2D uGroundTex1;
uniform float uHasTex1;
uniform float uMultiplied;

// Texels around a spot, as a share of its texture, whose color its blades average
const float COLOR_SPREAD = 0.006;

vec4 WallTexel(sampler2D tex, vec2 uv) {
    vec2 d = vec2(COLOR_SPREAD, -COLOR_SPREAD);
    return 0.25 * (textureLod(tex, uv + d.xx, 0.0) + textureLod(tex, uv + d.xy, 0.0) +
                   textureLod(tex, uv + d.yx, 0.0) + textureLod(tex, uv + d.yy, 0.0));
}

// The wall's own color around the spot, mixed as its textures are, in the light plants there take
vec3 WallColor(PlantSpot spot) {
    vec3 t0 = WallTexel(uGroundTex0, spot.uv0).rgb;
    vec3 t1 = uHasTex1 > 0.5 ? WallTexel(uGroundTex1, spot.uv1).rgb : t0;
    return (uMultiplied > 0.5 ? t0 * t1 : mix(t0, t1, uShare)) * spot.light;
}
)";

// Moss on walls
static const char* kWallMossVsMain = R"(

// The clump map's square that holds a wall's plants, by the axis it faces most along
int WallSquare(vec3 n) {
    vec3 a = abs(n);
    return a.x >= a.y && a.x >= a.z ? MOSS_CLUMP_WALL_X : (a.z >= a.y ? MOSS_CLUMP_WALL_Z : MOSS_CLUMP_WALL_Y);
}

// Where a point lies on its square's world plane, so a wall's triangles share one grid of clumps
vec2 OnSquare(vec3 pos, int square) {
    return square == MOSS_CLUMP_WALL_X ? pos.zy : (square == MOSS_CLUMP_WALL_Z ? pos.xy : pos.xz);
}

void main() {
    PlantSpot spot;
    int clump;
    if (!ThisPlantSpot(spot, clump)) {
        Collapse();
        return;
    }
    float amount = WallAmount(spot, KIND_MOSS);
    float reachFade = ThinScale(PlacedClumpLevel(clump), distance(spot.root, uEye));
    int square = WallSquare(spot.normal);
    vec3 chances;
    bool grows = amount > 0.0 && reachFade > 0.0 &&
                 MossClumpCell(square, floor(OnSquare(spot.root, square) / uMossClumpCell), chances);
    float size;
    if (grows) {
        MossGrowth(chances, amount, Fullness(amount), grows, size);
    }
    if (!grows) {
        Collapse();
        return;
    }
    vec3 color = uMossSurfaceColor > 0.5 ? WallColor(spot) : spot.light;
    MossBlade(spot.root, spot.normal, color, spot.seed, spot.hash, (gl_VertexID % uClumpVerts) / BLADE_VERTS,
              size * reachFade);
}
)";

// Grass on walls, in clumps as the ground's grass grows, where growth maps paint lawn or town grass on them: the
// ground's grass, standing out from the wall and drooping as steep grass does, and turning upright toward the wall's
// top edge to meet the ground's. Lawn takes the wall's own colors there as the ground's lawn does the ground's, in the
// light plants there take.
static const char* kWallGrassVsMain = R"(
uniform float uHasGroundMap;

// Blades on walls take their wall's sun shadows by leaning their normals this far toward its, as moss does
const float WALL_SHARE = 0.6;
// ...and those shadowed as the ground's grass is, as far as it does
const float GROUND_SHARE = 0.8;
// How far behind a wall's face the ground on its top is looked for
const float TOP_PROBE = 4.0;

// The wind along the wall, so it never carries blades into it
vec3 WindAlong(vec3 base, vec3 normal) {
    vec3 wind = Wind(base) * uWind;
    return wind - normal * dot(wind, normal);
}

// How near a spot lies to its wall's top edge, from 1 there to 0 the corner radius below it. The top is the ground behind
// the wall's face on the ground map, or where the map has none there, the top of the spot's triangle.
float NearTop(PlantSpot spot) {
    vec3 outward = vec3(spot.normal.x, 0.0, spot.normal.z);
    if (length(outward) < 0.3) {
        return 0.0;
    }
    float top = spot.top;
    ivec2 texel;
    if (uHasGroundMap > 0.5 && MapTexel(spot.root.xz - normalize(outward).xz * TOP_PROBE, texel) &&
        HeightAt(texel) >= NO_GROUND) {
        top = uMapCenter.y + HeightAt(texel);
    }
    float below = top - spot.root.y;
    return below < -1.0 ? 0.0 : clamp(1.0 - below / uCornerRadius, 0.0, 1.0);
}

// A blade of a clump on the wall: fanned out around the spot as the ground's are around theirs, growing out from the
// wall, turned upright toward its top edge
GrassBlade WallBlade(PlantSpot spot, int blade, float clumpScale, vec3 normal) {
    GrassBlade b;
    b.hash = Hash4(spot.seed * 1.37 + float(blade) * 17.13);
    vec3 tangent1, tangent2;
    SurfaceFrame(spot.normal, tangent1, tangent2);
    float angle = float(blade) * GOLDEN_ANGLE + spot.hash.x * 6.2832;
    vec3 outward = tangent1 * cos(angle) + tangent2 * sin(angle);
    ShapeBlade(b, spot.root, clumpScale, outward, cross(spot.normal, outward), spot.normal);
    GrowAlong(b, normal);
    b.bend = outward * mix(BLADE_LEAN.x, BLADE_LEAN.y, b.hash.z) + WindAlong(spot.root, spot.normal);
    return b;
}

void main() {
    PlantSpot spot;
    int clump;
    if (!ThisPlantSpot(spot, clump)) {
        Collapse();
        return;
    }
    float lawn = WallAmount(spot, KIND_LAWN);
    float town = WallAmount(spot, KIND_TOWN_GRASS);
    float amount = min(lawn + town, 1.0);
    float dist = distance(spot.root, uEye);
    float reachFade = ThinScale(PlacedClumpLevel(clump), dist);
    int blade = (gl_VertexID % uClumpVerts) / BLADE_VERTS;
    if (amount <= 0.0 || spot.hash.z >= amount * uDensity || reachFade <= 0.0 || blade >= BladeCount(dist, false)) {
        Collapse();
        return;
    }
    float clumpScale =
        uHeight * (0.65 + 0.7 * spot.hash.w) * PatchScale(spot.root.xz) * Fullness(amount) * reachFade;
    float nearTop = NearTop(spot);
    vec3 normal = TurnToward(spot.normal, vec3(0.0, 1.0, 0.0), nearTop);
    GrassBlade b = WallBlade(spot, blade, clumpScale, normal);
    bool isTown = spot.hash.y * amount < town;
    vec3 color = isTown ? TownGrassColor(spot.light, b.hash) : WallColor(spot);
    // Near the top, as many blades as the corner has turned are shadowed as the ground's grass is, so the two meet
    // without a line where one is in the wall's shadow and the other isn't
    gAsGround = Hash4(b.hash.zw * 7.7).x < nearTop;
    EmitGrassBlade(b, color, normal, gAsGround ? GROUND_SHARE : WALL_SHARE);
}
)";

// Ivy climbing walls. Each plant's top is a spot the growth map paints and it roots on the floor below, which the
// backend found; it chose fewer of the spots the higher above their floors they lie, so a painted wall is thick with
// stems near the floor and fewer reach higher. Where no floor lies close enough below, and on ceilings, the plant
// hangs from the spot instead: down the wall, or in the air under a ceiling, its leaves turned every way around it
// and the whole plant swinging in the wind. A plant is a main stem and up to five branches, each a flat strip along
// the wall of VINE_ROWS rows, curving through a few points that turn it this way and that; then its leaves,
// IVY_LEAF_VERTS each: a short stem out from the stalk, then a three-lobed blade lying along the wall, cupped a little
// along its middle.
static const char* kWallVinesVsMain = R"(
uniform vec4 uVineStems;     // Winding, wandering, chance of each split, stalk width
uniform vec2 uVineLeaves;    // Leaf size, spacing between leaves
uniform vec3 uVineSway;      // How far the wind moves leaves, how stiff they are, and how much they bounce
uniform float uVineHangSway; // How far the wind swings plants hanging in the air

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
// Radians off straight up a stem may turn: nearly sideways, never down. Hanging ones the same, the other way up.
const float STEEPEST = 1.45;
// Plants hanging in the air from ceilings (surfaces facing down further than CEILING_FACING, which the backend defines)
// hang nearly straight: they turn this share as far as those on walls
const float DANGLE_TURN = 0.15;
// How far a plant hanging in the air swings at its tip, as a share of its length, for each share of a blade's height
// the wind leans grass
const float HANG_SWING = 0.5;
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

// The plant this vertex draws part of. Its frame is its wall's, but up runs the way its stems grow: down for one
// hanging. One hanging in the air lies in an upright plane turned its own way.
struct Plant {
    vec3 root; // Where its stems set out: their root, or the spot it hangs from
    vec3 up;   // The way its stems grow
    vec3 side; // Across it
    vec3 normal;
    bool dangles; // Hanging in the air, from a ceiling
    float down;   // Which way along up is down the wall: -1, or 1 for a plant hanging
    float wander; // How far its stems turn, as a share of the settings'
    vec3 swing;   // How far the wind swings its tip, as a share of its main stem's length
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
        float turn =
            (Hash4(plant.seed * 1.37 + float(stem * 8 + k) * 3.11).x * 2.0 - 1.0) * TURN * uVineStems.x * plant.wander;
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

// A point of the plant at rest, across and along it from its root
vec3 WallPoint(vec2 offset) {
    return plant.root + plant.side * offset.x + plant.up * offset.y;
}

// How far the wind moves a point of a plant hanging in the air this far along it: the further along, the further
vec3 Swung(float along) {
    return plant.swing * (along * along / max(plant.length[0], 1.0));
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
    plant.away[b] = (b % 2 == 0 ? 1.0 : -1.0) * (0.08 + 0.9 * uVineStems.y) * (0.6 + 0.6 * h.w) * plant.wander;
    plant.width[b] = StemWidth(parent, plant.splitAt[b]) * 0.8;
}

// The plant's frame: along its wall, its stems growing up it or hanging down it, or for one hanging from a ceiling, in
// an upright plane turned its own way
void PlantFrame(PlantSpot spot, bool hangs) {
    plant.dangles = spot.normal.y < -CEILING_FACING;
    plant.down = hangs ? 1.0 : -1.0;
    plant.wander = plant.dangles ? DANGLE_TURN : 1.0;
    if (plant.dangles) {
        float turn = spot.hash.z * 6.2832;
        plant.normal = vec3(cos(turn), 0.0, sin(turn));
        plant.up = vec3(0.0, -1.0, 0.0);
    } else {
        plant.normal = spot.normal;
        plant.up = normalize(vec3(0.0, 1.0, 0.0) - spot.normal * spot.normal.y) * -plant.down;
    }
    plant.side = cross(plant.normal, plant.up);
}

// The plant at a spot: climbing to it from a root at a height below, or hanging from it down to a height. The backend
// chose the spot by the growth map's amount there, and only hangs plants from ceilings. A plant hanging in the air
// swings in the wind, unless it's wanted at rest.
bool GrowPlant(PlantSpot spot, float endY, bool hangs, float scale, bool atRest) {
    plant.hash = spot.hash;
    plant.seed = spot.seed;
    PlantFrame(spot, hangs);
    if (plant.dangles && !hangs) {
        return false;
    }
    float along = max(abs(spot.root.y - endY), 2.0) / abs(plant.up.y);
    plant.root = hangs ? spot.root : spot.root - plant.up * along;
    // The main stem wanders less than its branches, and grows long enough to reach about the spot (or the height a
    // hanging one ends at, which the backend chose at random)
    plant.heading = uVineStems.y * STEEPEST * 0.75 * (spot.hash.x * 2.0 - 1.0) * plant.wander;
    plant.length[0] = along * (hangs ? 1.0 : 0.95 + 0.15 * spot.hash.y) / max(cos(plant.heading), 0.4);
    plant.width[0] = uVineStems.w * scale * mix(0.6, 1.0, min(along / 60.0, 1.0));
    plant.swing = plant.dangles && !atRest ? Wind(spot.root) * uVineHangSway * HANG_SWING : vec3(0.0);
    for (int b = 1; b < STEMS; b++) {
        GrowBranch(b);
    }
    return true;
}

// The way a stalk or leaf's light comes off what it grows on: its wall's normal, or hanging in the air, up and toward
// the camera, so it's lit about as the ground under it is
vec3 RestNormal(vec3 pos) {
    if (!plant.dangles) {
        return plant.normal;
    }
    vec2 toEye = uEye.xz - pos.xz;
    vec2 level = dot(toEye, toEye) > 1e-4 ? normalize(toEye) : vec2(0.0);
    return normalize(vec3(level.x, 1.0, level.y));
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
    vec2 offset = CurvePoint(s, dir);
    vec3 center = WallPoint(offset) + Swung(offset.y);
    vec3 tangent = WallDir(dir);
    vec3 across = cross(plant.normal, tangent);
    if (plant.dangles) {
        // A stalk in the air turns its width to the camera, unless the camera lies along it
        vec3 facing = cross(tangent, uEye - center);
        across = dot(facing, facing) > 1e-6 ? facing : plant.side;
    }
    across = normalize(across);
    float standoff = plant.dangles ? 0.0 : STALK_STANDOFF;
    vec3 pos = center + across * side * StemWidth(stem, s) * 0.5 + plant.normal * standoff;
    float shade = (1.0 - 0.3 * abs(side)) * 0.9;
    Emit(pos, light * STALK_TONE * shade, LeafNormal(across, tangent, side, pos, RestNormal(pos), WALL_SHARE));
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

// A leaf's frame at rest: where its stem leaves the stalk and meets the blade, the way the blade's middle runs, across
// it, the way its face looks, and the way of what it lies along; then how far the wind moves it all, hanging in the air
struct Leaf {
    vec3 drift;
    vec3 node;
    vec3 base;
    vec3 along;
    vec3 across;
    vec3 face;
    vec3 wall;
    float size;
    float grown; // 0 for the newest at a stem's very end, 1 once grown
    int stem;
    vec4 hash;
};

// The upright plane a leaf lies along, across and down it as the plant's are: its wall, or hanging in the air, turned
// about the stalk its own way, so the leaves face every way around it
void LeafFrame(vec4 hash, out vec3 wall, out vec3 side) {
    wall = plant.normal;
    if (plant.dangles) {
        float turn = Hash4(hash.yz * 5.1 + 2.7).x * 6.2832;
        wall = vec3(cos(turn), 0.0, sin(turn));
    }
    side = cross(wall, plant.up);
}

// Leaves alternate sides along a stalk. Each stem reaches out to the side and a little off the wall; its blade lies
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
    vec3 side;
    LeafFrame(l.hash, l.wall, side);
    vec2 offset = CurvePoint(s, dir);
    l.drift = Swung(offset.y);
    l.node = WallPoint(offset) + l.wall * (plant.dangles ? 0.0 : STALK_STANDOFF);
    vec3 tangent = WallDir(dir);
    float alt = (index % 2 == 0) == (l.hash.y < 0.5) ? 1.0 : -1.0;
    l.grown = smoothstep(0.0, NEW_GROWTH * uVineLeaves.x, len - s);
    l.size = uVineLeaves.x * scale * (0.9 + 0.1 * l.hash.z) * mix(NEWEST_LEAF, 1.0, l.grown);
    vec3 outward = normalize(cross(l.wall, tangent)) * alt;
    vec3 stemDir = normalize(normalize(outward + tangent * 0.3) + l.wall * 0.35);
    l.base = l.node + stemDir * l.size * PETIOLE + l.wall * l.hash.w * 0.15 * l.size;
    float turn = alt * (0.25 + 1.2 * l.hash.x);
    vec3 pointing = side * sin(turn) + plant.up * (plant.down * cos(turn));
    l.along = normalize(pointing + l.wall * mix(REST_TILT.x, REST_TILT.y, l.hash.w));
    l.across = normalize(cross(l.wall, l.along));
    l.face = normalize(cross(l.along, l.across));
    l.face *= sign(dot(l.face, l.wall) + 1e-4);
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
    vec3 springy = uWindDir * (0.7 + 0.35 * dot(sway, uWindDir)) * bounce;
    vec3 pull = mix(sway, springy, uVineSway.z) * uVineSway.x;
    return pull + l.face * length(pull) * (0.4 + 0.4 * l.hash.w);
}

// v turned about a unit axis by the angle whose sine and cosine are given
vec3 Turn(vec3 v, vec3 axis, float sine, float cosine) {
    return v * cosine + cross(axis, v) * sine + axis * dot(axis, v) * (1.0 - cosine);
}

// Kept off the wall: the further the wind turns a blade toward it, the more it eases off, approaching the angle at
// which its tip would touch a flat wall without reaching it. Its stem holds it off the wall that far. In the air
// there's no wall.
vec3 OffWall(Leaf l, vec3 tip) {
    if (plant.dangles) {
        return tip;
    }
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

// The spot this instance's plant tops out at or hangs from, and whether it hangs
PlantSpot ThisPlantSpot(out bool hangs) {
    hangs = aClumps.x < 0;
    Corner a, b, c;
    TriangleCorners(hangs ? -1 - aClumps.x : aClumps.x, a, b, c);
    vec2 at = intBitsToFloat(aClumps.yz);
    return SpotOn(a, b, c, at, TriangleSeed(a, b) + at * 97.0);
}

// This instance's plant, and how large it grows this far off; false where none grows
bool GrowThisPlant(out PlantSpot spot, out float scale) {
    bool hangs;
    spot = ThisPlantSpot(hangs);
    scale = 1.0 - smoothstep(uReach * 0.8, uReach, distance(spot.root, uEye));
    return scale > 0.0 && GrowPlant(spot, intBitsToFloat(aClumps.w), hangs, scale, false);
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
    // Its room was judged at rest, where leaves claimed it; it moves with its stalk
    pos += l.drift;
    // Two tones: the upper half, which the cup turns from the sky, is shaded, and the blade darkens into its stem; its
    // middle is lighter
    vec3 halfNormal = normalize(l.face - l.across * halfSide * CUP);
    float shade = (upper ? HALF_SHADES.y : HALF_SHADES.x) * mix(0.85, 1.0, smoothstep(0.0, 0.45, at.x)) *
                  (edge ? 1.0 : 1.06) * (0.92 + 0.16 * l.hash.z);
    vec3 tone = row < 2 ? STALK_TONE : TOWN_GRASS_TONES[int(l.hash.y < 0.5)];
    vec3 facing = halfNormal * sign(dot(halfNormal, uEye - pos) + 1e-4);
    vec3 normal = normalize(mix(facing, RestNormal(pos), WALL_SHARE));
    Emit(pos, light * tone * shade, normal);
}

void main() {
    PlantSpot spot;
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
    bool hangs;
    PlantSpot spot = ThisPlantSpot(hangs);
    return GrowPlant(spot, intBitsToFloat(aClumps.w), hangs, 1.0, true) && PlaceLeaf(gl_VertexID, 1.0, l);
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

} // namespace Fast::PostFxShaders
