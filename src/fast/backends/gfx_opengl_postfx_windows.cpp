#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

constexpr int kWindowMapSize = 512;
// How much wider than the opening each view is, so the shadows at its edge stay in view; WINDOW_VIEW_MARGIN in the
// shaders must match
constexpr float kWindowViewMargin = 1.25f;
// Each view starts this far outside the opening
constexpr float kWindowViewLead = 2.0f;
constexpr float kMinWindowReach = 100.0f;

// The view along a window's light, the plane of its opening and how big the opening looks from the light
struct WindowView {
    float viewProj[16];
    float plane[4]; // Unit normal into the room, and offset
    float halfSize[2];
};

// The opening's plane, its normal turned into the room: the side the light travels toward
void OpeningPlane(const PostFxWindow& w, Vec3 toLight, float plane[4]) {
    Vec3 n = Normalize(Cross(ToVec3(w.edges[0]), ToVec3(w.edges[1])));
    if (Dot(n, toLight) > 0.0f) {
        n = Scale(n, -1.0f);
    }
    plane[0] = n.x;
    plane[1] = n.y;
    plane[2] = n.z;
    plane[3] = -Dot(n, ToVec3(w.corner));
}

// Orthographic view looking along the light at the opening, column-major for GLSL. Across the view it spans the
// opening with a margin; in depth it runs from just outside the opening to the light's reach into the room.
WindowView BuildWindowView(const PostFxWindow& w) {
    WindowView view = {};
    Vec3 l = Normalize(ToVec3(w.dir));
    Vec3 across = ToVec3(w.edges[0]);
    Vec3 up = ToVec3(w.edges[1]);
    Vec3 x = Normalize(Sub(across, Scale(l, Dot(across, l))));
    Vec3 y = Cross(l, x);
    Vec3 corner = ToVec3(w.corner);
    Vec3 center = Add(corner, Scale(Add(across, up), 0.5f));
    view.halfSize[0] = std::max(0.5f * (std::fabs(Dot(across, x)) + std::fabs(Dot(up, x))), 1.0f);
    view.halfSize[1] = std::max(0.5f * (std::fabs(Dot(across, y)) + std::fabs(Dot(up, y))), 1.0f);

    float nearDepth = Dot(corner, l);
    for (Vec3 c : { Add(corner, across), Add(corner, up), Add(Add(corner, across), up) }) {
        nearDepth = std::max(nearDepth, Dot(c, l));
    }
    nearDepth += kWindowViewLead;
    float reach = std::max(w.reach, kMinWindowReach);

    float hx = view.halfSize[0] * kWindowViewMargin;
    float hy = view.halfSize[1] * kWindowViewMargin;
    float* m = view.viewProj;
    std::fill(m, m + 16, 0.0f);
    m[0] = x.x / hx;
    m[4] = x.y / hx;
    m[8] = x.z / hx;
    m[12] = -Dot(center, x) / hx;
    m[1] = y.x / hy;
    m[5] = y.y / hy;
    m[9] = y.z / hy;
    m[13] = -Dot(center, y) / hy;
    // -1 at the near end, 1 a reach further into the room
    m[2] = -2.0f * l.x / reach;
    m[6] = -2.0f * l.y / reach;
    m[10] = -2.0f * l.z / reach;
    m[14] = 2.0f * nearDepth / reach - 1.0f;
    m[15] = 1.0f;

    OpeningPlane(w, l, view.plane);
    return view;
}

} // namespace

// What stands in each window's light, from its opening into the room. Only what lies inside the room casts, so the
// wall around the opening and the window's own pane don't.
void PostFxOGL::RenderWindowMaps(const PostFxFrame& frame) {
    mWindowCount = 0;
    EnsureDepthAtlas(mWindowAtlas, kWindowMapSize * POSTFX_MAX_WINDOWS, kWindowMapSize, "window map");
    if (!mWindowAtlas.complete) {
        return;
    }
    const PostFxParams& params = *frame.params;
    int count = std::clamp(params.numWindows, 0, POSTFX_MAX_WINDOWS);
    BeginDepthPass(mWindowAtlas, false);
    for (int i = 0; i < count; i++) {
        WindowView view = BuildWindowView(params.windows[i]);
        std::copy(view.viewProj, view.viewProj + 16, mWindowViewProj[i]);
        std::copy(view.plane, view.plane + 4, mWindowPlane[i]);
        std::copy(view.halfSize, view.halfSize + 2, mWindowHalfSize[i]);
        BeginDepthView(i * kWindowMapSize, 0, kWindowMapSize);
        DrawCasters(frame, mWindowViewProj[i], false, false, mWindowPlane[i]);
    }
    EndDepthPass();
    mWindowCount = count;
}

// The windows drawn this frame, with their light times strength; none at strength 0
void PostFxOGL::SetWindowUniforms(Program& p, const PostFxFrame& frame, float strength) {
    int count = strength > 0.0f ? mWindowCount : 0;
    glUniform1i(p.Loc("uWindowCount"), count);
    if (count == 0) {
        return;
    }
    float dirs[POSTFX_MAX_WINDOWS * 3], colors[POSTFX_MAX_WINDOWS * 3], reach[POSTFX_MAX_WINDOWS];
    for (int i = 0; i < count; i++) {
        const PostFxWindow& w = frame.params->windows[i];
        Vec3 dir = Normalize(ToVec3(w.dir));
        dirs[i * 3] = dir.x;
        dirs[i * 3 + 1] = dir.y;
        dirs[i * 3 + 2] = dir.z;
        for (int j = 0; j < 3; j++) {
            colors[i * 3 + j] = w.color[j] * strength;
        }
        reach[i] = std::max(w.reach, kMinWindowReach);
    }
    glUniformMatrix4fv(p.Loc("uWindowViewProj"), count, GL_FALSE, &mWindowViewProj[0][0]);
    glUniform4fv(p.Loc("uWindowPlane"), count, &mWindowPlane[0][0]);
    glUniform2fv(p.Loc("uWindowHalfSize"), count, &mWindowHalfSize[0][0]);
    glUniform3fv(p.Loc("uWindowDir"), count, dirs);
    glUniform3fv(p.Loc("uWindowColor"), count, colors);
    glUniform1fv(p.Loc("uWindowReach"), count, reach);
    BindTexture(kUnitWindowMap, mWindowAtlas.map.id);
}

} // namespace Fast
#endif
