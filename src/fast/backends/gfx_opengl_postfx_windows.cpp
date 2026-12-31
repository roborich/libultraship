#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace Fast {

namespace {

constexpr int kWindowMapSize = 512;
// Each view starts this far outside the opening
constexpr float kWindowViewLead = 2.0f;
constexpr float kMinWindowReach = 100.0f;
// Light running nearer than this (the cosine) along the opening's plane barely gets through it
constexpr float kMinWindowFacing = 0.05f;
// World units the edge of the light blurs over at the opening, and more for every unit it has come through, for the
// sky it is from
constexpr float kWindowSoftBase = 1.0f;
constexpr float kWindowSpread = 0.02f;
// How much wider than the opening each view is, before the blur of the light's edge at its reach is added
constexpr float kWindowViewMargin = 1.25f;

// Looking along a window's light at its opening
struct WindowBasis {
    Vec3 l;            // Toward the light
    Vec3 x, y;         // Across the view
    Vec3 nearCenter;   // The middle of the view's near end
    float halfSize[2]; // Half the opening's width and height as the light sees it
    float viewHalf[2]; // Half the view's
    float nearDepth;   // Along l, just outside the opening
    float reach;       // World units the view reaches into the room
};

float WindowSoftness(float travel) {
    return kWindowSoftBase + travel * kWindowSpread;
}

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

// False when the light runs along the opening, which lets next to none of it through
bool BuildWindowBasis(const PostFxWindow& w, WindowBasis& b) {
    Vec3 across = ToVec3(w.edges[0]);
    Vec3 up = ToVec3(w.edges[1]);
    b.l = Normalize(ToVec3(w.dir));
    if (std::fabs(Dot(Normalize(Cross(across, up)), b.l)) < kMinWindowFacing) {
        return false;
    }
    b.x = Normalize(Sub(across, Scale(b.l, Dot(across, b.l))));
    b.y = Cross(b.l, b.x);
    b.reach = std::max(w.reach, kMinWindowReach);
    float edgeBlur = 0.5f * WindowSoftness(b.reach);
    b.halfSize[0] = std::max(0.5f * (std::fabs(Dot(across, b.x)) + std::fabs(Dot(up, b.x))), 1.0f);
    b.halfSize[1] = std::max(0.5f * (std::fabs(Dot(across, b.y)) + std::fabs(Dot(up, b.y))), 1.0f);
    for (int i = 0; i < 2; i++) {
        b.viewHalf[i] = b.halfSize[i] * kWindowViewMargin + edgeBlur;
    }

    Vec3 corner = ToVec3(w.corner);
    b.nearDepth = Dot(corner, b.l);
    for (Vec3 c : { Add(corner, across), Add(corner, up), Add(Add(corner, across), up) }) {
        b.nearDepth = std::max(b.nearDepth, Dot(c, b.l));
    }
    b.nearDepth += kWindowViewLead;
    Vec3 center = Add(corner, Scale(Add(across, up), 0.5f));
    b.nearCenter = Add(center, Scale(b.l, b.nearDepth - Dot(center, b.l)));
    return true;
}

// Orthographic view looking along the light at the opening, column-major for GLSL. Across the view it spans the
// opening with a margin; in depth it runs from just outside the opening to the light's reach into the room.
void WindowViewProj(const WindowBasis& b, float m[16]) {
    float hx = b.viewHalf[0], hy = b.viewHalf[1];
    std::fill(m, m + 16, 0.0f);
    m[0] = b.x.x / hx;
    m[4] = b.x.y / hx;
    m[8] = b.x.z / hx;
    m[12] = -Dot(b.nearCenter, b.x) / hx;
    m[1] = b.y.x / hy;
    m[5] = b.y.y / hy;
    m[9] = b.y.z / hy;
    m[13] = -Dot(b.nearCenter, b.y) / hy;
    // -1 at the near end, 1 a reach further into the room
    m[2] = -2.0f * b.l.x / b.reach;
    m[6] = -2.0f * b.l.y / b.reach;
    m[10] = -2.0f * b.l.z / b.reach;
    m[14] = 2.0f * b.nearDepth / b.reach - 1.0f;
    m[15] = 1.0f;
}

// Whether any of a window's light may show: its view, from the opening to its reach, isn't wholly off screen
bool LightMayShow(const PostFxFrame& frame, const WindowBasis& b) {
    Vec3 corners[8];
    for (int i = 0; i < 8; i++) {
        Vec3 p = Add(b.nearCenter, Scale(b.x, i & 1 ? b.viewHalf[0] : -b.viewHalf[0]));
        p = Add(p, Scale(b.y, i & 2 ? b.viewHalf[1] : -b.viewHalf[1]));
        corners[i] = i & 4 ? Sub(p, Scale(b.l, b.reach)) : p;
    }
    return PostFxCornersVisible(&frame.viewProj[0][0], corners, false);
}

void StoreLitWindow(const PostFxWindow& w, const WindowBasis& b, PostFxLitWindows& out, int i) {
    WindowViewProj(b, out.viewProj[i]);
    OpeningPlane(w, b.l, out.plane[i]);
    out.size[i][0] = b.halfSize[0];
    out.size[i][1] = b.halfSize[1];
    out.size[i][2] = b.viewHalf[0];
    out.size[i][3] = b.viewHalf[1];
    out.dir[i][0] = b.l.x;
    out.dir[i][1] = b.l.y;
    out.dir[i][2] = b.l.z;
    std::copy(w.color, w.color + 3, out.color[i]);
    out.reach[i] = b.reach;
    out.pane[i] = std::max(w.pane, 0.0f);
}

} // namespace

// The layout and constants the window shaders are compiled with
const char* WindowShaderDefines() {
    static const std::string defines = "#define MAX_WINDOWS " + std::to_string(PostFxLitWindows::kMax) +
                                       "\n#define WINDOW_MAP_SIZE " + std::to_string(kWindowMapSize) +
                                       "\n#define WINDOW_SOFT_BASE " + std::to_string(kWindowSoftBase) +
                                       "\n#define WINDOW_SPREAD " + std::to_string(kWindowSpread) + "\n";
    return defines.c_str();
}

// The windows the game sent whose light may show, in its order (nearest first), as many as are lit
void PostFxOGL::SelectWindows(const PostFxFrame& frame) {
    mWindows.count = 0;
    const PostFxParams& params = *frame.params;
    if (!PostFxWantsWindowLight(params)) {
        return;
    }
    int sent = std::clamp(params.numWindows, 0, POSTFX_MAX_WINDOWS);
    for (int i = 0; i < sent && mWindows.count < PostFxLitWindows::kMax; i++) {
        WindowBasis basis;
        if (BuildWindowBasis(params.windows[i], basis) && LightMayShow(frame, basis)) {
            StoreLitWindow(params.windows[i], basis, mWindows, mWindows.count++);
        }
    }
}

// What stands in each lit window's light, from its opening into the room. Only what lies inside the room casts, so
// the wall around the opening and the window's own pane don't.
void PostFxOGL::RenderWindowMaps(const PostFxFrame& frame) {
    mWindowMapsValid = false;
    if (!Ready(mShadowKeepProgram)) {
        return;
    }
    EnsureDepthAtlas(mWindowAtlas, kWindowMapSize * PostFxLitWindows::kMax, kWindowMapSize, "window map");
    if (!mWindowAtlas.complete) {
        return;
    }
    BeginDepthPass(mWindowAtlas, false);
    for (int i = 0; i < mWindows.count; i++) {
        BeginDepthView(i * kWindowMapSize, 0, kWindowMapSize);
        DrawCasters(frame, { .viewProj = mWindows.viewProj[i], .keepPlane = mWindows.plane[i] });
    }
    EndDepthPass();
    mWindowMapsValid = true;
}

// How many windows light the scene at this strength: none at 0 or without their maps
int PostFxOGL::LitWindowCount(float strength) const {
    return strength > 0.0f && mWindowMapsValid ? mWindows.count : 0;
}

// The lit windows, with their light times strength
void PostFxOGL::SetWindowUniforms(Program& p, float strength) {
    int count = LitWindowCount(strength);
    glUniform1i(p.Loc("uWindowCount"), count);
    if (count == 0) {
        return;
    }
    float colors[PostFxLitWindows::kMax][3];
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < 3; j++) {
            colors[i][j] = mWindows.color[i][j] * strength;
        }
    }
    glUniformMatrix4fv(p.Loc("uWindowViewProj"), count, GL_FALSE, &mWindows.viewProj[0][0]);
    glUniform4fv(p.Loc("uWindowPlane"), count, &mWindows.plane[0][0]);
    glUniform4fv(p.Loc("uWindowSize"), count, &mWindows.size[0][0]);
    glUniform3fv(p.Loc("uWindowDir"), count, &mWindows.dir[0][0]);
    glUniform3fv(p.Loc("uWindowColor"), count, &colors[0][0]);
    glUniform1fv(p.Loc("uWindowReach"), count, mWindows.reach);
    glUniform1fv(p.Loc("uWindowPane"), count, mWindows.pane);
    BindTexture(kUnitWindowMap, mWindowAtlas.map.id);
}

} // namespace Fast
#endif
