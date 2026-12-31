#pragma once

// GLSL for post-fx ice crystals, placed over the triangles of ground and walls alike as plants on walls are placed over
// theirs (kPlacedPlantsVs), with the plants' shared code before it. ICE_KIND, ICE_SPIKES,
// GROUND_FACING, ICE_FULL_DISTANCE and ICE_THIN_POWER come from the backend.

namespace Fast::PostFxShaders {

// A crystal is a small flat card of ice standing off its surface, leaning some way: a row of spikes that overlap at
// their feet and part into a jagged edge, some with a barb split off them. Where the growth map paints less, fewer
// grow, in patches, and they are smaller with thinner spikes, down to fine hairs. An instance (aClumps: triangle,
// patch, first, count) draws uInstanceClumps of the count crystals on a patch of a triangle, from its first on. They
// never move but with the actor they grow on.
static const char* kIceVsMain = R"(
uniform vec2 uIce; // Coverage and size
uniform int uInstanceClumps;
uniform sampler2D uHeights0; // The surface's normal maps, whose alpha parallax carves it to
uniform sampler2D uHeights1;
uniform vec4 uViewport;
uniform float uOnActor;     // The surface is an actor's, which may move
uniform vec2 uHeightDepths; // How deep each reaches, in its texture's repeats; 0 for none

const int KIND_ICE = ICE_KIND;
// How far cards lean off the surface's normal, in radians: far enough to show from straight in front of a wall
const vec2 ICE_LEAN = vec2(0.2, 1.05);
// A card's width as a share of its size, and how many of its spikes grow. The last ICE_BARBS may split off others.
const vec2 ICE_CARD_WIDTH = vec2(0.5, 1.0);
const int ICE_BARBS = 2;
const int ICE_FEWEST = 3;
// Spikes' lengths as shares of the card's size, how far they fan out from its middle to its sides and turn by chance
// besides, in radians, and half their width at the foot
const vec2 ICE_SPIKE_LENGTH = vec2(0.5, 1.0);
const float ICE_FAN = 0.45;
const float ICE_SPIKE_TURN = 0.35;
const vec2 ICE_SPIKE_WIDTH = vec2(0.1, 0.2);
const float ICE_BARB_TURN = 0.6;
// Cards start this share of their size under the surface, so no gap shows below them
const float ICE_SINK = 0.08;
// Where the map paints next to nothing, crystals shrink to this and their spikes thin to this
const float ICE_SPARSE_SIZE = 0.45;
const float ICE_SPARSE_WIDTH = 0.4;
// World units across the patches crystals thin out in, or on actors how many a repeat of the texture has, and how much
// more or less likely they grow there
const float ICE_PATCH_SPAN = 14.0;
const float ICE_ACTOR_PATCHES = 8.0;
const float ICE_PATCHINESS = 1.6;
// Each crystal is between these, and darkens toward its foot
const vec3 ICE_TONES[2] = vec3[2](vec3(1.0), vec3(0.82, 0.89, 0.99));
const float ICE_FOOT_SHADE = 0.76;
const float ICE_TIP_SHADE = 1.1;
// How much larger crystals far off grow at most, for those that no longer do
const float ICE_FILL_MOST = 1.8;
// How far crystals stray from where they would lie evenly, as a share of the space between them, so they don't line up
const float ICE_STRAY = 0.75;

struct Spike {
    vec2 foot; // Across and up the card
    vec2 dir;
    float len;
    float halfWidth;
};

// Where a point of a patch lies on its triangle, both as shares along their second and third sides. Triangles split at
// the middles of their sides into four, over and over; a patch's code is a 1, then which quarter was taken each time.
vec2 PatchToTriangle(vec2 at, int patchCode) {
    for (int code = patchCode; code > 1; code /= 4) {
        int quarter = code % 4;
        at = quarter == 3 ? 0.5 - at * 0.5 : at * 0.5 + 0.5 * vec2(float(quarter == 1), float(quarter == 2));
    }
    return at;
}

// How far off a crystal still grows, by its rank among its patch's, a share of their count: however many of the first
// are taken, they lie spread about evenly
float VanishDistance(float rank) {
    return ICE_FULL_DISTANCE * pow(rank, -1.0 / ICE_THIN_POWER);
}

// Crystals shrink away as they near where they vanish, and at the end of the reach, and those left grow larger to fill
// in for the rest
float DistanceScale(float rank, float dist) {
    float vanish = VanishDistance(rank);
    float left = min(pow(ICE_FULL_DISTANCE / max(dist, 1.0), ICE_THIN_POWER), 1.0);
    return min(inversesqrt(left), ICE_FILL_MOST) * (1.0 - smoothstep(vanish * 0.75, vanish, dist)) *
           (1.0 - smoothstep(uReach * 0.8, uReach, dist));
}

// The size of a texture's repeat on a triangle, in world units: the scene shader's TextureGradients and WorldPerUv
float RepeatSize(vec3 ab, vec3 ac, vec2 uvAb, vec2 uvAc, vec2 size) {
    const float MAX_STRETCH = 2.0;
    vec3 n = cross(ab, ac);
    float invArea = 1.0 / max(dot(n, n), 1e-30);
    vec3 gradU = (cross(ac, n) * uvAb.x + cross(n, ab) * uvAc.x) * invArea;
    vec3 gradV = (cross(ac, n) * uvAb.y + cross(n, ab) * uvAc.y) * invArea;
    float texelU = inversesqrt(max(dot(gradU, gradU), 1e-30)) / size.x;
    float texelV = inversesqrt(max(dot(gradV, gradV), 1e-30)) / size.y;
    float texel = min(sqrt(texelU * texelV), sqrt(MAX_STRETCH) * min(texelU, texelV));
    return texel * sqrt(size.x * size.y);
}

// How deep a height map carves the surface at uv, in world units, eased off as the scene shader's ParallaxMapDepth and
// ParallaxOffset do. pixel is the size of one on the surface.
float CarvedDepth(sampler2D heights, vec2 uv, float depth, float repeat, float facing, float pixel) {
    const float MAX_SHIFT = 0.12;
    const float MAX_WORLD_DEPTH = 50.0;
    float tanView = sqrt(max(1.0 - facing * facing, 0.0)) / facing;
    float fade = smoothstep(0.5, 2.0, depth * repeat / pixel) * smoothstep(0.1, 0.25, facing);
    float deepest = min(min(depth * fade, MAX_SHIFT / max(tanView, 1e-6)) * repeat, MAX_WORLD_DEPTH);
    vec2 size = vec2(textureSize(heights, 0));
    float lod = max(log2(pixel * sqrt(size.x * size.y) / repeat), 0.0);
    return deepest * (1.0 - textureLod(heights, uv, lod).a);
}

// How deep parallax makes the surface look at a spot, seen from this far off and this squarely
float SurfaceSink(PlantSpot spot, float dist, float facing) {
    if (facing <= 0.1 || max(uHeightDepths.x, uHeightDepths.y) <= 0.0) {
        return 0.0;
    }
    Corner a, b, c;
    TriangleCorners(aClumps.x, a, b, c);
    vec3 ab = b.pos - a.pos, ac = c.pos - a.pos;
    float focal = length(vec3(uViewProj[0][1], uViewProj[1][1], uViewProj[2][1]));
    float pixel = dist * 2.0 / (focal * uViewport.w * facing);
    float sink = 0.0;
    if (uHeightDepths.x > 0.0) {
        float repeat = RepeatSize(ab, ac, b.uv0 - a.uv0, c.uv0 - a.uv0, vec2(textureSize(uHeights0, 0)));
        sink += CarvedDepth(uHeights0, spot.uv0, uHeightDepths.x, repeat, facing, pixel);
    }
    if (uHeightDepths.y > 0.0) {
        float repeat = RepeatSize(ab, ac, b.uv1 - a.uv1, c.uv1 - a.uv1, vec2(textureSize(uHeights1, 0)));
        sink += CarvedDepth(uHeights1, spot.uv1, uHeightDepths.y, repeat, facing, pixel);
    }
    return sink;
}

// A point of a crystal sunk with the surface parallax carves. The surface's depth stays that of its flat triangle, so
// the crystal is drawn toward the eye until its foot meets that, which looks the same and stays in front of it.
vec3 SunkWithSurface(vec3 pos, PlantSpot spot) {
    vec3 toEye = uEye - spot.root;
    float dist = length(toEye);
    float above = dot(toEye, spot.normal);
    float sink = SurfaceSink(spot, dist, above / max(dist, 1e-3));
    return sink > 0.0 ? mix(pos - spot.normal * sink, uEye, sink / (above + sink)) : pos;
}

// An actor's triangle keeps its crystals as it moves by its texture coordinates, which stay as they are
vec2 IceSeed(Corner a, Corner b, Corner c) {
    return uOnActor > 0.5 ? Hash4(a.uv0 * 1.37 + b.uv0 * 2.41 + c.uv0.yx * 3.19).xy * 1000.0 : TriangleSeed(a, b);
}

// This vertex's crystal, false past its patch's last
bool ThisCrystal(out PlantSpot spot, out float rank) {
    int crystal = aClumps.z + gl_VertexID / uClumpVerts;
    if (crystal >= aClumps.w) {
        return false;
    }
    Corner a, b, c;
    TriangleCorners(aClumps.x, a, b, c);
    vec2 seed = IceSeed(a, b, c) + Hash4(vec2(float(aClumps.y) * 0.137, float(aClumps.y % 1024))).xy * 100.0;
    // The first few lie furthest apart, so they stray furthest: those left far off don't line up either
    vec2 toward = Hash4(seed + float(crystal) * vec2(3.17, 1.93)).zw * 2.0 - 1.0;
    vec2 stray = toward * ICE_STRAY / sqrt(float(crystal + 1));
    vec2 at = fract(Hash4(seed).xy + float(crystal) * R2_STEP + stray);
    at = at.x + at.y > 1.0 ? 1.0 - at : at;
    rank = (float(crystal) + 0.5) / float(aClumps.w);
    spot = SpotOn(a, b, c, PatchToTriangle(at, aClumps.y), seed + float(crystal) * vec2(1.618, 2.414));
    return true;
}

// The amount painted turned up in some places and down in others, but not where it is none or full
float PatchyAmount(float amount, PlantSpot spot) {
    vec3 pos = spot.root;
    vec2 p = uOnActor > 0.5 ? spot.uv0 * ICE_ACTOR_PATCHES
                            : vec2(pos.x + pos.y * 0.71, pos.z - pos.y * 0.83) / ICE_PATCH_SPAN;
    float noise = ValueNoise(p) * 0.65 + ValueNoise(p * 2.9 + 17.0) * 0.35;
    return clamp(amount + (noise - 0.5) * ICE_PATCHINESS * 4.0 * amount * (1.0 - amount), 0.0, 1.0);
}

// One of the spikes in a card's row, as shares of its size
Spike RowSpike(int i, int count, float cardWidth, vec2 seed) {
    vec4 h = Hash4(seed * 1.31 + float(i) * 19.19);
    float along = (float(i) + 0.2 + 0.6 * h.x) / float(count) - 0.5;
    float turn = along * 2.0 * ICE_FAN + (h.y - 0.5) * 2.0 * ICE_SPIKE_TURN;
    Spike s;
    s.foot = vec2(along * cardWidth, -ICE_SINK);
    s.dir = vec2(sin(turn), cos(turn));
    s.len = mix(ICE_SPIKE_LENGTH.x, ICE_SPIKE_LENGTH.y, h.z);
    s.halfWidth = mix(ICE_SPIKE_WIDTH.x, ICE_SPIKE_WIDTH.y, h.w);
    return s;
}

// A shorter spike that splits off another part way up it, to one side
Spike BarbOf(Spike host, vec2 seed) {
    vec4 h = Hash4(seed * 1.73 + 5.7);
    float turn = (h.x < 0.5 ? -1.0 : 1.0) * ICE_BARB_TURN * (0.7 + 0.6 * h.y);
    Spike s;
    s.foot = host.foot + host.dir * host.len * mix(0.25, 0.5, h.z);
    s.dir = vec2(host.dir.x * cos(turn) + host.dir.y * sin(turn), host.dir.y * cos(turn) - host.dir.x * sin(turn));
    s.len = host.len * mix(0.3, 0.5, h.w);
    s.halfWidth = host.halfWidth * 0.6;
    return s;
}

void main() {
    PlantSpot spot;
    float rank;
    if (!ThisCrystal(spot, rank)) {
        Collapse();
        return;
    }
    float amount = WallAmount(spot, KIND_ICE) * uIce.x;
    float reachFade = DistanceScale(rank, distance(spot.root, uEye));
    vec4 h = spot.hash;
    vec4 g = Hash4(spot.seed * 2.3 + 41.0);
    int spike = (gl_VertexID % uClumpVerts) / 3;
    int row = ICE_FEWEST + int(g.x * float(ICE_SPIKES - ICE_BARBS - ICE_FEWEST + 1) * 0.999);
    bool barb = spike >= ICE_SPIKES - ICE_BARBS;
    if (h.z >= PatchyAmount(amount, spot) || reachFade <= 0.0 || (!barb && spike >= row)) {
        Collapse();
        return;
    }
    vec3 n = spot.normal;
    vec3 tangent1, tangent2;
    SurfaceFrame(n, tangent1, tangent2);
    float angle = h.x * 6.2832;
    vec3 outward = cos(angle) * tangent1 + sin(angle) * tangent2;
    float lean = mix(ICE_LEAN.x, ICE_LEAN.y, h.y);
    vec3 up = n * cos(lean) + outward * sin(lean);
    vec3 across = cross(n, outward);

    float size = uIce.y * mix(ICE_SPARSE_SIZE, 1.0, smoothstep(0.0, 0.8, amount)) * (0.6 + 0.8 * h.w) * reachFade;
    float cardWidth = mix(ICE_CARD_WIDTH.x, ICE_CARD_WIDTH.y, g.y);
    int host = (spike + int(g.z * 8.0)) % row;
    Spike s = RowSpike(barb ? host : spike, row, cardWidth, spot.seed);
    if (barb) {
        s = BarbOf(s, spot.seed + float(spike));
    }
    s.halfWidth *= mix(ICE_SPARSE_WIDTH, 1.0, amount);

    int corner = gl_VertexID % 3; // The foot's two, then the tip
    float side = corner == 2 ? 0.0 : float(corner) * 2.0 - 1.0;
    vec2 card = s.foot + (corner == 2 ? s.dir * s.len : vec2(s.dir.y, -s.dir.x) * side * s.halfWidth);
    vec3 pos = spot.root + (across * card.x + up * card.y) * size;
    pos = SunkWithSurface(pos, spot);
    vec3 tone = mix(ICE_TONES[0], ICE_TONES[1], g.w);
    float shade = mix(ICE_FOOT_SHADE, ICE_TIP_SHADE, clamp(card.y, 0.0, 1.0));
    gAsGround = n.y >= GROUND_FACING;
    Emit(pos, spot.light * tone * shade, LeafNormal(across, up, side, pos, n, 0.85));
}
)";

} // namespace Fast::PostFxShaders
