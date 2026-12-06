#pragma once

// GLSL for post-fx flowers on the ground, placed over the ground's triangles as plants on walls are placed over theirs
// (kPlacedPlantsVs), with the plants' shared code before it. FLOWER_VERTS and FIRST_FLOWER_KIND come from the backend.

namespace Fast::PostFxShaders {

// A flower is a bunch of the game's flowers drawn on two upright cards crossed at its stem, each a strip of two rows.
// Each kind is one of uFlowerCount images side by side in the atlas, FIRST_FLOWER_KIND the first. A spot grows a
// flower at the chance its kinds' amounts give together, of one kind or another in the share of their amounts. Flowers
// sway in the grass's wind from their stem up, and are lit as the ground under them is, without its color.
static const char* kFlowerVsMain = R"(
uniform int uFlowerCount;
uniform float uFlowerSize;
uniform float uFlowerAspect; // An image's width over its height
uniform float uWind;
out vec2 vUv;

const int CARD_VERTS = FLOWER_VERTS / 2;
const int CARD_POINTS = CARD_VERTS - 2; // Without the repeated ends
// Flowers grow this much smaller or larger than the size, and sink this share of their height into the ground, so
// uneven ground shows no gap under them
const vec2 SIZE_RANGE = vec2(0.75, 1.25);
const float SINK = 0.05;
// The share of an image left out at its sides, so its neighbour's edge doesn't bleed in
const float UV_INSET = 0.01;

// Each flower kind's amount in a growth map texel
vec4 FlowerKinds(vec4 texel) {
    ivec2 kinds = TexelKinds(texel) - FIRST_FLOWER_KIND;
    vec4 amounts = vec4(0.0);
    for (int i = 0; i < 4; i++) {
        amounts[i] = max(kinds.x == i ? texel.r : 0.0, kinds.y == i ? texel.b : 0.0);
    }
    return amounts;
}

// Mixed as the textures are. A texture without a map takes the other's. Kinds without an image grow none.
vec4 FlowerAmounts(PlantSpot spot) {
    vec4 m0 = uHasGrowth.x > 0.5 ? FlowerKinds(textureLod(uGrowth0, spot.uv0, 0.0)) : vec4(0.0);
    vec4 m1 = uHasGrowth.y > 0.5 ? FlowerKinds(textureLod(uGrowth1, spot.uv1, 0.0)) : vec4(0.0);
    vec4 amounts = uHasGrowth.x > 0.5 && uHasGrowth.y > 0.5 ? mix(m0, m1, uShare) : (uHasGrowth.x > 0.5 ? m0 : m1);
    return amounts * vec4(lessThan(ivec4(0, 1, 2, 3), ivec4(uFlowerCount)));
}

// The kind a roll from 0 to 1 picks, in the share of their amounts
int PickKind(vec4 amounts, float roll) {
    float at = roll * (amounts.x + amounts.y + amounts.z + amounts.w);
    for (int i = 0; i < 3; i++) {
        if (at < amounts[i]) {
            return i;
        }
        at -= amounts[i];
    }
    return 3;
}

void main() {
    PlantSpot spot;
    int clump;
    if (!ThisPlantSpot(spot, clump)) {
        Collapse();
        return;
    }
    vec4 amounts = FlowerAmounts(spot);
    vec4 bare = 1.0 - amounts;
    float chance = 1.0 - bare.x * bare.y * bare.z * bare.w;
    float reachFade = ThinScale(PlacedClumpLevel(clump), distance(spot.root, uEye));
    if (spot.hash.z >= chance || reachFade <= 0.0) {
        Collapse();
        return;
    }
    int kind = PickKind(amounts, spot.hash.w);
    int vertex = gl_VertexID % uClumpVerts;
    int card = vertex / CARD_VERTS;
    int point = clamp(vertex % CARD_VERTS - 1, 0, CARD_POINTS - 1);
    float t = float(point / 2) * 0.5; // Up the card
    float s = float(point % 2);       // Across it

    float height = uFlowerSize * mix(SIZE_RANGE.x, SIZE_RANGE.y, spot.hash.y) * reachFade;
    float angle = spot.hash.x * 3.1416 + float(card) * 1.5708;
    vec3 across = vec3(cos(angle), 0.0, sin(angle));
    vec3 up = vec3(0.0, 1.0, 0.0);
    vec3 wind = Wind(spot.root) * uWind;
    vec3 pos = spot.root + up * height * (t - SINK) + across * (s - 0.5) * height * uFlowerAspect +
               wind * height * t * t;
    // The second card shows the image mirrored, so the bunch looks fuller from the side
    float u = mix(UV_INSET, 1.0 - UV_INSET, card == 0 ? s : 1.0 - s);
    vUv = vec2((float(kind) + u) / float(uFlowerCount), 1.0 - t);
    vec3 tangent = normalize(up + wind * 2.0 * t);
    vec3 light = spot.surfaceLight;
    float gray = max(light.r, max(light.g, light.b));
    Emit(pos, vec3(gray * mix(0.85, 1.05, t)), LeafNormal(across, tangent, s * 2.0 - 1.0, pos, spot.normal, 0.8));
}
)";

// Flowers' cards are cut out where their image is clear
static const char* kFlowerFs = R"(
in vec3 vColor;
in vec3 vNormal;
in float vFog;
in vec2 vUv;
uniform sampler2D uFlowers;
uniform vec3 uFogColor;
uniform float uFogOn;
layout(location = 0) out vec4 oColor;
layout(location = 1) out vec4 oNormal;
layout(location = 2) out vec4 oMaterial;
layout(location = 3) out vec4 oSurfaceNormal;
layout(location = 4) out vec4 oRelief;
layout(location = 5) out vec4 oMotion; // Plants stay where they grow
void main() {
    vec4 image = texture(uFlowers, vUv);
    if (image.a < 0.5) {
        discard;
    }
    oColor = vec4(mix(vColor * image.rgb, uFogColor, vFog * uFogOn), 1.0);
    oNormal = vec4(0.0);
    oMaterial = vec4(0.0);
    oSurfaceNormal = vec4(normalize(vNormal) * 0.5 + 0.5, GRASS_NORMAL_ALPHA);
    oRelief = vec4(0.0);
    oMotion = vec4(0.0);
}
)";

} // namespace Fast::PostFxShaders
