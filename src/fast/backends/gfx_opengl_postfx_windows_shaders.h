#pragma once

// Built-in GLSL for daylight through windows. See gfx_opengl_postfx_shaders.h for how programs are put together.

namespace Fast::PostFxShaders {

// Each window's light comes from one direction and only reaches what it can through the window's opening. Its view
// looks along the light from just outside the opening, a little wider than it, and holds what stands in the light's
// way in the window's column of an atlas.
static const char* kPreludeWindows = R"(
const int MAX_WINDOWS = 4;
uniform int uWindowCount;
uniform mat4 uWindowViewProj[MAX_WINDOWS];
uniform vec4 uWindowPlane[MAX_WINDOWS];    // xyz = unit normal into the room; dot(xyz, p) + w = distance into it
uniform vec3 uWindowDir[MAX_WINDOWS];      // Toward the light, out through the opening
uniform vec3 uWindowColor[MAX_WINDOWS];    // Times the strength setting of the pass that reads it
uniform vec2 uWindowHalfSize[MAX_WINDOWS]; // Half the opening's width and height as the light sees it, world units
uniform float uWindowReach[MAX_WINDOWS];   // World units the view reaches into the room
uniform sampler2DShadow uWindowMap;

const float WINDOW_VIEW_MARGIN = 1.25; // How much wider than the opening each view is; must match kWindowViewMargin
const float WINDOW_SOFT_BASE = 1.0;    // World units the edge of the light blurs over at the opening
const float WINDOW_SPREAD = 0.02;      // ...and more for every unit it has come through, for the sky it is from
const float WINDOW_CORNER = 0.35;      // Rounding of the opening's corners, as a share of its shorter half
const float WINDOW_BIAS = 1.5;         // World units
const float WINDOW_NORMAL_OFFSET = 1.0;

const vec2 kWindowDisk8[8] = vec2[](vec2(-0.326, -0.406), vec2(-0.840, -0.074), vec2(-0.203, 0.621),
                                    vec2(0.962, -0.195), vec2(0.519, 0.767), vec2(0.185, -0.893),
                                    vec2(0.896, 0.412), vec2(-0.792, -0.598));

// xy = [0, 1] across window i's view, z = [0, 1] from just outside the opening to the view's reach
vec3 WindowCoord(int i, vec3 p) {
    return (uWindowViewProj[i] * vec4(p, 1.0)).xyz * 0.5 + 0.5;
}

// How far the light has come through window i to reach a point, along its direction; negative outside the room
float WindowTravel(int i, vec3 p) {
    vec4 plane = uWindowPlane[i];
    return (dot(plane.xyz, p) + plane.w) / max(-dot(plane.xyz, uWindowDir[i]), 0.05);
}

// World units the edge of window i's light blurs over, once it has come `travel` units
float WindowSoftness(float travel) {
    return WINDOW_SOFT_BASE + travel * WINDOW_SPREAD;
}

// 1 inside the light let through by window i's rounded opening, 0 outside, with a soft edge between
float WindowOpening(int i, vec2 uv, float travel) {
    vec2 h = uWindowHalfSize[i];
    vec2 fromCenter = abs(uv - 0.5) * 2.0 * WINDOW_VIEW_MARGIN * h;
    float r = WINDOW_CORNER * min(h.x, h.y);
    vec2 d = fromCenter - h + r;
    float dist = length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r;
    float soft = WindowSoftness(travel);
    return 1.0 - smoothstep(-0.5 * soft, 0.5 * soft, dist);
}

// Hardware-compared tap of window i's column of the atlas: 1 where its light reaches depth z
float WindowTap(int i, vec2 uv, float z) {
    float texel = 1.0 / float(textureSize(uWindowMap, 0).y);
    vec2 c = clamp(uv, texel, 1.0 - texel);
    return textureLod(uWindowMap, vec3((c.x + float(i)) / float(MAX_WINDOWS), c.y, z), 0.0);
}

// How much of window i's light reaches a surface: through the opening and past what stands in its way
float WindowVisibility(int i, vec3 pos, vec3 n, mat2 rot) {
    float travel = WindowTravel(i, pos);
    if (travel <= 0.0 || dot(n, uWindowDir[i]) <= 0.0) {
        return 0.0;
    }
    vec3 uvz = WindowCoord(i, pos + n * WINDOW_NORMAL_OFFSET);
    float open = uvz.z < 1.0 ? WindowOpening(i, uvz.xy, travel) : 0.0;
    if (open <= 0.0) {
        return 0.0;
    }
    // Shadows soften as the light's edge does, a world unit at a time converted to the view's
    vec2 spread = 0.3 * WindowSoftness(travel) / (2.0 * WINDOW_VIEW_MARGIN * uWindowHalfSize[i]);
    float bias = WINDOW_BIAS / uWindowReach[i];
    float lit = 0.0;
    for (int k = 0; k < 8; k++) {
        lit += WindowTap(i, uvz.xy + rot * kWindowDisk8[k] * spread, uvz.z - bias);
    }
    return open * lit / 8.0;
}

// Each window's share of its light at a surface, by window
vec4 WindowLights(vec3 pos, vec3 n, mat2 rot) {
    vec4 visibility = vec4(0.0);
    for (int i = 0; i < uWindowCount; i++) {
        visibility[i] = WindowVisibility(i, pos, n, rot);
    }
    return visibility;
}

const float WINDOW_AIR = 1.0 / 150.0; // Share of the light the dust in a room's air scatters per world unit
const int WINDOW_SHAFT_STEPS = 12;

// The stretch of a line from a to b, as shares of it, that lies inside the [0, 1] box. Empty when y <= x.
vec2 BoxSpan(vec3 a, vec3 b) {
    vec3 d = b - a;
    vec3 safe = mix(vec3(1e-6), d, greaterThan(abs(d), vec3(1e-6)));
    vec3 t0 = -a / safe;
    vec3 t1 = (1.0 - a) / safe;
    vec3 lo = min(t0, t1);
    vec3 hi = max(t0, t1);
    return vec2(max(max(lo.x, lo.y), max(lo.z, 0.0)), min(min(hi.x, hi.y), min(hi.z, 1.0)));
}

// The light window i's shaft scatters toward the eye along a view ray that ends sceneDist away. The view is
// orthographic, so points along the ray have their view coordinates blended from those of its ends.
vec3 WindowShaft(int i, vec3 dir, float sceneDist, float noise) {
    float rayLen = min(sceneDist, uWindowReach[i] * 2.0);
    vec3 a = WindowCoord(i, uEye);
    vec3 b = WindowCoord(i, uEye + dir * rayLen);
    vec2 span = BoxSpan(a, b);
    if (span.y <= span.x) {
        return vec3(0.0);
    }
    float bias = WINDOW_BIAS / uWindowReach[i];
    float lit = 0.0;
    for (int k = 0; k < WINDOW_SHAFT_STEPS; k++) {
        vec3 uvz = mix(a, b, mix(span.x, span.y, (float(k) + noise) / float(WINDOW_SHAFT_STEPS)));
        float open = WindowOpening(i, uvz.xy, uvz.z * uWindowReach[i]);
        if (open > 0.0) {
            // It thins out over the far half of its reach rather than ending at it
            lit += open * WindowTap(i, uvz.xy, uvz.z - bias) * (1.0 - smoothstep(0.5, 1.0, uvz.z));
        }
    }
    float stepLen = (span.y - span.x) * rayLen / float(WINDOW_SHAFT_STEPS);
    // Mostly onward from the window, but enough to every side that the shaft shows across the view
    float phase = 0.3 + 0.4 * Phase(0.5, dot(dir, uWindowDir[i]));
    return uWindowColor[i] * (lit * stepLen * WINDOW_AIR * phase);
}

vec3 WindowShafts(vec3 dir, float sceneDist, float noise) {
    vec3 glow = vec3(0.0);
    for (int i = 0; i < uWindowCount; i++) {
        glow += WindowShaft(i, dir, sceneDist, noise);
    }
    return glow;
}
)";

} // namespace Fast::PostFxShaders
