#pragma once

// Built-in GLSL for daylight through windows. See gfx_opengl_postfx_shaders.h for how programs are put together.

namespace Fast::PostFxShaders {

// Each window's light comes from one direction and only reaches what it can through the window's opening. Its view
// looks along the light from just outside the opening, a little wider than it, and holds what stands in the light's
// way in the window's column of an atlas. MAX_WINDOWS, WINDOW_MAP_SIZE, WINDOW_SOFT_BASE and WINDOW_SPREAD come from
// the backend.
static const char* kPreludeWindows = R"(
uniform int uWindowCount;
uniform mat4 uWindowViewProj[MAX_WINDOWS];
uniform vec4 uWindowPlane[MAX_WINDOWS]; // xyz = unit normal into the room; dot(xyz, p) + w = distance into it
uniform vec3 uWindowDir[MAX_WINDOWS];   // Toward the light, out through the opening
uniform vec3 uWindowColor[MAX_WINDOWS]; // Times the strength setting of the pass that reads it
uniform vec4 uWindowSize[MAX_WINDOWS];  // Half the opening's width and height as the light sees it, then the view's
uniform float uWindowReach[MAX_WINDOWS]; // World units the view reaches into the room
uniform float uWindowPane[MAX_WINDOWS];  // How brightly what lies in the opening glows
uniform sampler2DShadow uWindowMap;

const float WINDOW_CORNER = 0.35; // Rounding of the opening's corners, as a share of its shorter half
const float WINDOW_BIAS = 1.5;    // World units
const float WINDOW_NORMAL_OFFSET = 1.0;
const float WINDOW_FADE = 0.7; // Share of its reach past which the light thins out, gone at the reach
const float WINDOW_SHADOW_SPREAD = 0.3; // Of the light's blurred edge, how far its shadows blur
const float WINDOW_TEXEL = 1.0 / float(WINDOW_MAP_SIZE);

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

// The light thins out toward the end of its reach (z) rather than ending at it
float WindowFade(float z) {
    return 1.0 - smoothstep(WINDOW_FADE, 1.0, z);
}

// 1 inside the light let through by window i's rounded opening, 0 outside, with a soft edge between
float WindowOpening(int i, vec2 uv, float travel) {
    vec2 h = uWindowSize[i].xy;
    vec2 fromCenter = abs(uv - 0.5) * 2.0 * uWindowSize[i].zw;
    float r = WINDOW_CORNER * min(h.x, h.y);
    vec2 d = fromCenter - h + r;
    float dist = length(max(d, 0.0)) + min(max(d.x, d.y), 0.0) - r;
    float soft = WindowSoftness(travel);
    return 1.0 - smoothstep(-0.5 * soft, 0.5 * soft, dist);
}

// Hardware-compared tap of window i's column of the atlas: 1 where its light reaches depth z
float WindowTap(int i, vec2 uv, float z) {
    vec2 c = clamp(uv, WINDOW_TEXEL, 1.0 - WINDOW_TEXEL);
    return textureLod(uWindowMap, vec3((c.x + float(i)) / float(MAX_WINDOWS), c.y, z), 0.0);
}

// How much of window i's light reaches a surface: through the opening and past what stands in its way
float WindowVisibility(int i, vec3 pos, vec3 n, mat2 rot) {
    float travel = WindowTravel(i, pos);
    if (travel <= 0.0 || dot(n, uWindowDir[i]) <= 0.0) {
        return 0.0;
    }
    vec3 uvz = WindowCoord(i, pos + n * WINDOW_NORMAL_OFFSET);
    float open = WindowOpening(i, uvz.xy, travel) * WindowFade(uvz.z);
    if (open <= 0.0) {
        return 0.0;
    }
    // Shadows soften as the light's edge does, a world unit at a time converted to the view's
    vec2 spread = WINDOW_SHADOW_SPREAD * WindowSoftness(travel) / (2.0 * uWindowSize[i].zw);
    float bias = WINDOW_BIAS / uWindowReach[i];
    float lit = 0.0;
    for (int k = 0; k < 8; k++) {
        lit += WindowTap(i, uvz.xy + rot * kDisk8[k] * spread, uvz.z - bias);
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

// The light of the panes the sky shows through: what lies in a window's opening, or just outside it, glows with it
vec3 WindowPanes(vec3 pos) {
    const float PANE_DEPTH = 8.0; // World units outside the opening's plane that its panes may lie
    vec3 total = vec3(0.0);
    for (int i = 0; i < uWindowCount; i++) {
        float inside = dot(uWindowPlane[i].xyz, pos) + uWindowPlane[i].w;
        if (uWindowPane[i] > 0.0 && inside < 1.0 && inside > -PANE_DEPTH) {
            total += uWindowColor[i] * (uWindowPane[i] * WindowOpening(i, WindowCoord(i, pos).xy, 0.0));
        }
    }
    return total;
}

const float WINDOW_AIR = 1.0 / 150.0; // Share of the light the dust in a room's air scatters per world unit
const int WINDOW_SHAFT_STEPS = 12;

// The light window i's shaft scatters toward the eye along a view ray that ends sceneDist away, marched where the ray
// crosses the window's view. The view is orthographic, so view coordinates change evenly along the ray.
vec3 WindowShaft(int i, vec3 dir, float sceneDist, float noise) {
    vec3 eyeCoord = WindowCoord(i, uEye);
    vec3 perUnit = WindowCoord(i, uEye + dir) - eyeCoord;
    vec2 span = RayBox(eyeCoord, perUnit, vec3(0.0), vec3(1.0));
    span = vec2(max(span.x, 0.0), min(span.y, sceneDist));
    if (span.y <= span.x) {
        return vec3(0.0);
    }
    float stepLen = (span.y - span.x) / float(WINDOW_SHAFT_STEPS);
    float bias = WINDOW_BIAS / uWindowReach[i];
    float lit = 0.0;
    for (int k = 0; k < WINDOW_SHAFT_STEPS; k++) {
        float t = span.x + (float(k) + noise) * stepLen;
        float travel = WindowTravel(i, uEye + dir * t);
        if (travel <= 0.0) {
            continue;
        }
        vec3 uvz = eyeCoord + perUnit * t;
        float open = WindowOpening(i, uvz.xy, travel) * WindowFade(uvz.z);
        if (open > 0.0) {
            lit += open * WindowTap(i, uvz.xy, uvz.z - bias);
        }
    }
    return uWindowColor[i] * (lit * stepLen * WINDOW_AIR * ShaftPhase(dir, uWindowDir[i], 0.4));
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
