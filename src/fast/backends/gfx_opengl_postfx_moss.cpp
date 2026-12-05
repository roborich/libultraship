#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_plants.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

// The clump maps reach this far past moss's reach, as the ground map does, and their texels a side round up to a
// multiple of this
constexpr float kMossClumpMapMargin = 1.15f;
constexpr int kMossClumpMapRound = 64;
// The world's axes along each square's sides, as the camera's position gives them
constexpr int kMossClumpSquareAxes[kMossClumpSquares][2] = { { 0, 2 }, { 2, 1 }, { 0, 1 }, { 0, 2 } };

bool IsWallSquare(int square) {
    return square != kMossClumpGround;
}

} // namespace

// Where moss's plants within reach of the camera lie in their clumps: on the ground, and on walls if their growth maps
// grow it. With margin, as the ground map has, for the camera moving before they draw. Only the cells that came into
// reach since the last frame are drawn, unless the clumps changed.
void PostFxOGL::DrawMossClumpMaps(const PostFxFrame& frame, bool ground, bool walls) {
    const PostFxSettings& s = frame.params->settings;
    if (!s.moss || (!ground && !walls) || !Ready(mMossClumpMapProgram)) {
        return;
    }
    MossClumpMapKey& key = mMossClumpMapKey;
    const float cell = MossSpacing(s);
    const float span = MossClumpSpan(s);
    const int reachCells = (int)std::ceil(MossReach(s) * kMossClumpMapMargin / cell) + 1;
    const int size = std::min((reachCells * 2 + kMossClumpMapRound - 1) / kMossClumpMapRound * kMossClumpMapRound,
                              mMaxTextureSize / kMossClumpSquares);
    const bool kept = mMossClumpMap.fbo != 0 && key.size == size && key.cell == cell && key.span == span;
    EnsureTarget(mMossClumpMap, size * kMossClumpSquares, size, { GL_RGBA8 }, false);
    if (!mMossClumpMap.complete) {
        return;
    }
    if (!kept) {
        key = { cell, span, size, {} };
    }
    Program& p = mMossClumpMapProgram;
    glUseProgram(p.id);
    glUniform1f(p.Loc("uSize"), (float)size);
    glUniform1f(p.Loc("uCell"), cell);
    glUniform1f(p.Loc("uMossClumpSpan"), span);
    SetPassState();
    // The ground map's overlays may have left channels masked
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    BindFullscreen(mMossClumpMap.fbo, size * kMossClumpSquares, size);
    if (!kept) {
        // Spares a tiled GPU loading what's drawn over
        glClear(GL_COLOR_BUFFER_BIT);
    }
    glEnable(GL_SCISSOR_TEST);
    for (int square = 0; square < kMossClumpSquares; square++) {
        if (IsWallSquare(square) ? walls : ground) {
            DrawMossClumpSquare(square, frame.eye);
        }
    }
    glDisable(GL_SCISSOR_TEST);
}

// A square's cells around the camera that it doesn't hold yet
void PostFxOGL::DrawMossClumpSquare(int square, const float eye[3]) {
    const int size = mMossClumpMapKey.size;
    const float cell = mMossClumpMapKey.cell;
    MossClumpMapKey::Square& held = mMossClumpMapKey.squares[square];
    float origin[2], moved[2];
    for (int axis = 0; axis < 2; axis++) {
        origin[axis] = std::floor(eye[kMossClumpSquareAxes[square][axis]] / cell) - size / 2;
        moved[axis] = origin[axis] - held.origin[axis];
    }
    const bool whole = !held.held || std::abs(moved[0]) >= size || std::abs(moved[1]) >= size;
    held = { true, true, { origin[0], origin[1] } };
    if (!whole && moved[0] == 0.0f && moved[1] == 0.0f) {
        return;
    }
    Program& p = mMossClumpMapProgram;
    glUniform2fv(p.Loc("uOrigin"), 1, origin);
    glUniform1f(p.Loc("uSquare"), (float)square);
    glUniform1f(p.Loc("uAtRoots"), IsWallSquare(square) ? 0.0f : 1.0f);
    if (whole) {
        glScissor(square * size, 0, size, size);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        return;
    }
    for (int axis = 0; axis < 2; axis++) {
        // The cells along this side that came into reach: past the old last, or before the old first
        const float from = moved[axis] > 0.0f ? origin[axis] + size - moved[axis] : origin[axis];
        DrawMossClumpCells(square, axis, from, from + std::abs(moved[axis]));
    }
}

// A square's texels for the cells from one to another along a side, all of them along the other, in up to two runs
// where they wrap around its edge
void PostFxOGL::DrawMossClumpCells(int square, int axis, float from, float to) {
    const int size = mMossClumpMapKey.size;
    int first = (int)(from - std::floor(from / size) * size);
    int count = (int)(to - from);
    while (count > 0) {
        const int run = std::min(count, size - first);
        if (axis == 0) {
            glScissor(square * size + first, 0, run, size);
        } else {
            glScissor(square * size, first, size, run);
        }
        glDrawArrays(GL_TRIANGLES, 0, 3);
        first = 0;
        count -= run;
    }
}

// Whether the map holds the cells around this frame's camera, on the ground or on walls, for the plant spacing set
bool PostFxOGL::MossClumpsCurrent(bool walls, const PostFxSettings& s) const {
    return mMossClumpMapKey.squares[walls ? kMossClumpWallX : kMossClumpGround].current &&
           mMossClumpMapKey.cell == MossSpacing(s);
}

// Moss reads the map, from each square's first cells
void PostFxOGL::BindMossClumps(Program& p) {
    BindTexture(kUnitMossClumps, mMossClumpMap.Color().id);
    float origins[kMossClumpSquares * 2];
    for (int square = 0; square < kMossClumpSquares; square++) {
        origins[square * 2] = mMossClumpMapKey.squares[square].origin[0];
        origins[square * 2 + 1] = mMossClumpMapKey.squares[square].origin[1];
    }
    glUniform2fv(p.Loc("uMossClumpOrigins"), kMossClumpSquares, origins);
    glUniform1f(p.Loc("uMossClumpCell"), mMossClumpMapKey.cell);
}

} // namespace Fast

#endif
