#pragma once

// GLSL for footprints pressed into soft ground. Each is drawn over the pixels it may cover, into targets the opaque
// composite reads as it lights the ground (kFootprintRead).

namespace Fast::PostFxShaders {

// A quad on the screen around the box each footprint lies in
static const char* kFootprintVs = R"(
layout(location = 0) in vec4 aCenter;  // w = length, world units
layout(location = 1) in vec4 aUp;      // w = depth, world units
layout(location = 2) in vec4 aForward; // w = 1 for a left foot, -1 for a right one

uniform mat4 uViewProj;
uniform vec4 uViewport;
uniform vec2 uTexSize;

flat out vec3 vCenter;
flat out mat3 vAxes; // Toward the foot's outer side, up, and toward its toes
flat out float vLength;
flat out float vDepth; // In lengths

const vec3 REACH = vec3(0.5, 0.25, 0.75); // Of the box from its middle, in lengths, its lip included

void main() {
    vLength = aCenter.w;
    vDepth = aUp.w / aCenter.w;
    vCenter = aCenter.xyz;
    // Facing along z with y up, left is x
    vAxes = mat3(cross(aUp.xyz, aForward.xyz) * aForward.w, aUp.xyz, aForward.xyz);

    vec2 lo = vec2(1.0), hi = vec2(-1.0);
    bool aroundEye = false;
    for (int i = 0; i < 8; i++) {
        vec3 corner = vec3(ivec3(i, i >> 1, i >> 2) & 1) * 2.0 - 1.0;
        vec4 clip = uViewProj * vec4(vCenter + vAxes * (corner * REACH * vLength), 1.0);
        aroundEye = aroundEye || clip.w < 1.0;
        vec2 ndc = clip.xy / max(clip.w, 1.0);
        lo = min(lo, ndc);
        hi = max(hi, ndc);
    }
    lo = aroundEye ? vec2(-1.0) : max(lo, -1.0);
    hi = aroundEye ? vec2(1.0) : min(hi, 1.0);
    vec2 ndc = mix(lo, hi, vec2(gl_VertexID & 1, gl_VertexID >> 1));
    vec2 pixel = (ndc * 0.5 + 0.5) * uViewport.zw + uViewport.xy;
    gl_Position = vec4(pixel / uTexSize * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Works in the footprint's own space, in lengths of it: x toward the foot's outer side, y up, z toward its toes. Needs
// kLatticeNoise.
static const char* kFootprintFs = R"(
uniform sampler2D uSceneDepth;
uniform sampler2D uGBufferSurfaceNormal;
uniform float uSurfaceNormalsValid;

flat in vec3 vCenter;
flat in mat3 vAxes;
flat in float vLength;
flat in float vDepth;

// Both by how much the footprint covers the pixel, so later ones are pressed over earlier ones
layout(location = 0) out vec4 outPressed; // rg = tilt along x and z of the world, b = sun reaching it, a = cover
layout(location = 1) out vec4 outShade;   // r = how open it is to the light around it, g = how hard it is packed, a = cover

const vec2 COVER_EDGE = vec2(0.08, 0.18); // Distances from the sole's edge over which a footprint fades out
const float SLACK = 0.03;        // SoleDistance is off by a little, as the sole tapers
const float LIP = 0.2;           // Height of the lip pushed up beside it, of its depth
const float FULLY_PACKED = 0.17; // Depth, in lengths, that packs the ground as hard as it gets: snow's
const float LEVEL = 0.8;        // World units off its ground that a surface is still wholly pressed
const float OFF_LEVEL = 1.8;    // ...and from which it isn't at all, such as the boot standing in it
const float SMALLEST_SIZE = 5.0; // Pixels along it at which it is too small to show

// Distance from the edge of a boot's sole, negative within it: square and a little narrower at the heel, blunt at the
// toes, which turn in a little
float SoleDistance(vec2 q) {
    const float HALF_LENGTH = 0.48;
    q.x += 0.03 * smoothstep(0.1, 0.5, q.y);
    float halfWidth = mix(0.19, 0.235, smoothstep(-0.2, 0.15, q.y));
    float corner = mix(0.13, 0.21, smoothstep(-0.2, 0.2, q.y));
    vec2 past = abs(q) - vec2(halfWidth, HALF_LENGTH) + corner;
    return length(max(past, 0.0)) + min(max(past.x, past.y), 0.0) - corner;
}

float Highest() {
    return vDepth * LIP;
}

// Whether the surface is the ground: plants over it aren't, nor is what stands on it, which faces other ways
float IsGround(ivec2 p) {
    vec4 normal = uSurfaceNormalsValid > 0.5 ? texelFetch(uGBufferSurfaceNormal, p, 0) : vec4(0.0);
    if (normal.a < 0.1) {
        return 1.0;
    }
    vec3 n = normal.rgb * 2.0 - 1.0;
    return normal.a > 0.9 ? smoothstep(0.75, 0.9, dot(n, vAxes[1]) / max(length(n), 1e-3)) : 0.0;
}

// The way down along a view ray for each length down. Edge-on it would slide far past the footprint.
vec3 WayDown(vec3 dir) {
    return dir / max(-dir.y, 0.2);
}

// Whether the sole's edge lies too far off for the view ray to reach the footprint, however deep it meets the ground
bool PastFootprint(vec2 flatAt, vec3 dir) {
    return SoleDistance(flatAt) > COVER_EDGE.y + SLACK + length(dir.xz) * vDepth;
}

// Where a pixel's surface lies in the footprint
struct Spot {
    vec2 at;     // On the flat ground
    vec3 dir;    // WayDown
    float texel; // Size of a pixel there
    float cover; // How much of a footprint there would show; 0 where it is no ground of this one's
};

Spot SpotAt(ivec2 p) {
    Spot s = Spot(vec2(0.0), vec3(0.0), 0.0, 0.0);
    float depth = texelFetch(uSceneDepth, p, 0).r;
    if (IsSky(depth) || OutsideViewport(gl_FragCoord.xy)) {
        return s;
    }
    vec4 pos = UnprojectDepth(vec2(p) + 0.5, depth);
    vec3 local = (pos.xyz - vCenter) * vAxes;
    s.at = local.xz / vLength;
    s.dir = WayDown(normalize(pos.xyz - uEye) * vAxes);
    s.texel = pos.w * 1.2 / uViewport.w / vLength;
    if (abs(local.y) >= OFF_LEVEL || abs(s.at.x) > 0.55 || abs(s.at.y) > 0.75 || PastFootprint(s.at, s.dir)) {
        return s;
    }
    s.cover = IsGround(p) * (1.0 - smoothstep(LEVEL, OFF_LEVEL, abs(local.y))) *
              (1.0 - smoothstep(0.4 / SMALLEST_SIZE, 1.0 / SMALLEST_SIZE, s.texel));
    return s;
}

// How much less the sole presses down in front of its heel, which ends in a step
float ArchLift(float along) {
    return 0.35 * smoothstep(-0.18, -0.12, along) * (1.0 - smoothstep(-0.08, 0.14, along));
}

float gLip; // How much of a lip this footprint has, 0 to 1: many have none (ReadLip)

void ReadLip() {
    gLip = smoothstep(0.45, 0.75, LatticeNoise(vCenter.xz * 0.71 + 5.0));
}

// How high the ground is pushed up along the edge, 0 to 1, only here and there
float LipAt(vec2 q, float d) {
    if (gLip <= 0.0) {
        return 0.0;
    }
    float here = smoothstep(0.5, 0.8, LatticeNoise(q * 2.6 + vCenter.xz * 0.53 + 31.0));
    float across = (d - 0.06) / 0.05;
    return gLip * here * exp(-across * across);
}

// Height of the ground, 0 where nothing pressed it. The edge crumbles a little, each footprint's its own way. This is
// read many times a pixel, so noise is only read near the edge, where it shows.
float PressedHeight(vec2 q) {
    const float CRUMBLE = 0.025;
    const vec2 EDGE = vec2(-0.13, 0.03);
    float d = SoleDistance(q);
    if (d < EDGE.x - 0.5 * CRUMBLE) {
        return -vDepth * (1.0 - ArchLift(q.y));
    }
    if (d > (gLip > 0.0 ? 0.25 : EDGE.y + 0.5 * CRUMBLE)) {
        return 0.0;
    }
    d += (LatticeNoise(q * 7.0 + vCenter.xz * 0.37) - 0.5) * CRUMBLE;
    float inside = 1.0 - smoothstep(EDGE.x, EDGE.y, d);
    return vDepth * (LIP * LipAt(q, d) - inside * (1.0 - ArchLift(q.y)));
}

// Where the view ray through a point of the flat ground meets the pressed ground. dir: WayDown
vec2 SeenAt(vec2 q, vec3 dir) {
    const int STEPS = 10;
    float top = Highest();
    float span = (top + vDepth) / float(STEPS);
    float above = top - PressedHeight(q - dir.xz * top);
    for (int i = 1; i <= STEPS; i++) {
        float y = top - span * float(i);
        float gap = y - PressedHeight(q - dir.xz * y);
        if (gap <= 0.0) {
            y += span * gap / min(gap - above, -1e-5);
            return q - dir.xz * y;
        }
        above = gap;
    }
    return q + dir.xz * vDepth;
}

vec3 PressedNormal(vec2 q, float texel) {
    float e = max(texel, 0.012);
    float dx = PressedHeight(q + vec2(e, 0.0)) - PressedHeight(q - vec2(e, 0.0));
    float dz = PressedHeight(q + vec2(0.0, e)) - PressedHeight(q - vec2(0.0, e));
    return normalize(vec3(-dx, 2.0 * e, -dz));
}

// The share of the sun its edges let through to a point in it
float SunWithin(vec2 q, float height, vec3 toSun) {
    const int STEPS = 8;
    const float FURTHEST = 0.9;
    if (toSun.y <= 0.01) {
        return 1.0;
    }
    float far = min((Highest() - height) / toSun.y, FURTHEST);
    float shade = 0.0;
    for (int i = 1; i <= STEPS; i++) {
        float t = far * float(i) / float(STEPS);
        float over = PressedHeight(q + toSun.xz * t) - (height + toSun.y * t);
        shade = max(shade, over / (0.015 + 0.08 * t));
    }
    return 1.0 - clamp(shade, 0.0, 1.0);
}

void main() {
    outPressed = outShade = vec4(0.0);
    Spot s = SpotAt(ivec2(gl_FragCoord.xy));
    if (s.cover <= 0.0) {
        return;
    }
    ReadLip();
    vec2 q = SeenAt(s.at, s.dir);
    float cover = s.cover * (1.0 - smoothstep(COVER_EDGE.x, COVER_EDGE.y, SoleDistance(q)));
    if (cover <= 0.0) {
        return;
    }

    vec3 n = PressedNormal(q, s.texel * 0.5);
    vec2 tilt = (vAxes[0] * n.x + vAxes[2] * n.z).xz;
    float height = PressedHeight(q);
    float sun = uHasSun > 0.5 ? SunWithin(q, height, uLightDir * vAxes) : 1.0;
    float open = 1.0 - clamp(-height * 1.4, 0.0, 0.4);
    outPressed = vec4(tilt * 0.5 + 0.5, sun, 1.0) * cover;
    // Hardest at the bottom, and hardly at all in ground too firm to sink into
    float down = clamp(-height / max(vDepth, 1e-3), 0.0, 1.0);
    float packed = down * down * clamp(vDepth / FULLY_PACKED, 0.0, 1.0);
    outShade = vec4(open, packed, 0.0, 1.0) * cover;
}
)";

// For the opaque composite
static const char* kFootprintRead = R"(
uniform float uFootprintsOn;
uniform sampler2D uFootprints;
uniform sampler2D uFootprintShade;

struct Footprint {
    float cover; // How much of the pixel one covers
    vec2 tilt;   // Of the ground along x and z of the world
    float sun;   // Share of the sun its edges let in
    float open;  // Share of the light from all around
    float packed; // How hard the ground is packed
};

Footprint FootprintAt(ivec2 p) {
    if (uFootprintsOn < 0.5) {
        return Footprint(0.0, vec2(0.0), 1.0, 1.0, 0.0);
    }
    vec4 pressed = texelFetch(uFootprints, p, 0);
    float bare = 1.0 - pressed.a;
    vec4 shade = texelFetch(uFootprintShade, p, 0);
    return Footprint(pressed.a, pressed.rg * 2.0 - pressed.a, pressed.b + bare, shade.r + bare, shade.g);
}

// The ground's normal, `mapped`, as a footprint tilts it, which also packs its own bumps down. n is the flat ground's.
vec3 PressedInto(Footprint f, vec3 mapped, vec3 n) {
    const float SMOOTHED = 0.7;
    if (f.cover <= 0.0) {
        return mapped;
    }
    vec3 offset = vec3(f.tilt.x, -dot(f.tilt, n.xz) / max(n.y, 0.3), f.tilt.y);
    offset += (mapped - n * dot(mapped, n)) * (1.0 - SMOOTHED * f.packed);
    return normalize(n * sqrt(max(1.0 - dot(offset, offset), 0.01)) + offset);
}

// Packed ground is darker, as less light finds its way through it and what lies under it is nearer
void PackGround(Footprint f, inout vec3 color, inout Material mat) {
    const float DARKENED = 0.42;
    color *= 1.0 - DARKENED * f.packed;
    mat.sss *= 1.0 - f.packed;
}
)";

} // namespace Fast::PostFxShaders
