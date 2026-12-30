#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"

#include <algorithm>
#include <cstddef>
#include <iterator>

// Footprints pressed into soft ground, which the opaque composite lights as part of its surface

namespace Fast {

namespace {

// World units from the camera past which they are too small to show
constexpr float kFootprintReach = 2000.0f;

bool FootprintShows(const PostFxFrame& frame, const PostFxFootprint& print) {
    Vec3 center = ToVec3(print.pos);
    Vec3 away = Sub(center, ToVec3(frame.eye));
    if (print.depth <= 0.0f || print.length <= 0.0f || Dot(away, away) > kFootprintReach * kFootprintReach) {
        return false;
    }
    float r = print.length;
    PostFxBounds bounds{ { center.x - r, center.y - r, center.z - r }, { center.x + r, center.y + r, center.z + r } };
    return PostFxBoxVisible(&frame.viewProj[0][0], bounds, true);
}

void InstanceAttribute(GLuint index, size_t offset) {
    glEnableVertexAttribArray(index);
    glVertexAttribPointer(index, 4, GL_FLOAT, GL_FALSE, sizeof(PostFxFootprint), (const void*)offset);
    glVertexAttribDivisor(index, 1);
}

} // namespace

// The footprints in view, oldest first
void PostFxOGL::SelectFootprints(const PostFxFrame& frame) {
    mFootprints.clear();
    mFootprintsValid = false;
    if (!PostFxWantsFootprints(*frame.params)) {
        return;
    }
    const PostFxFootprint* prints = frame.params->footprints;
    std::copy_if(prints, prints + frame.params->numFootprints, std::back_inserter(mFootprints),
                 [&](const PostFxFootprint& print) { return FootprintShows(frame, print); });
    float deeper = frame.params->settings.footprintDepth;
    for (PostFxFootprint& print : mFootprints) {
        print.depth *= deeper;
    }
}

void PostFxOGL::EnsureFootprintBuffers() {
    if (mFootprintVao != 0) {
        return;
    }
    glGenVertexArrays(1, &mFootprintVao);
    glGenBuffers(1, &mFootprintVbo);
    glBindVertexArray(mFootprintVao);
    glBindBuffer(GL_ARRAY_BUFFER, mFootprintVbo);
    InstanceAttribute(0, offsetof(PostFxFootprint, pos));
    InstanceAttribute(1, offsetof(PostFxFootprint, up));
    InstanceAttribute(2, offsetof(PostFxFootprint, forward));
}

// Into mPressed: how the footprints tilt and shade the ground they cover
void PostFxOGL::DrawFootprints(const PostFxFrame& frame) {
    if (mFootprints.empty() || !Ready(mFootprintProgram)) {
        return;
    }
    EnsureTarget(mPressed, mWidth, mHeight, { GL_RGBA8, GL_RG8 }, false);
    if (!mPressed.complete) {
        return;
    }
    EnsureFootprintBuffers();
    glBindBuffer(GL_ARRAY_BUFFER, mFootprintVbo);
    glBufferData(GL_ARRAY_BUFFER, mFootprints.size() * sizeof(PostFxFootprint), mFootprints.data(), GL_STREAM_DRAW);

    SetViewUniforms(mFootprintProgram, frame);
    glUniform1f(mFootprintProgram.Loc("uSurfaceNormalsValid"), mSurfaceNormalsValid ? 1.0f : 0.0f);
    BindTexture(kUnitNoise, mNoise.id);
    BindTexture(kUnitGBufferSurfaceNormal, mGBuffer[2].id);
    BindFullscreen(mPressed.fbo, mWidth, mHeight);
    // Bare ground, whatever the game clears its colors to
    const float bare[4] = {};
    glClearBufferfv(GL_COLOR, 0, bare);
    glClearBufferfv(GL_COLOR, 1, bare);
    glBindVertexArray(mFootprintVao);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, (GLsizei)mFootprints.size());
    glDisable(GL_BLEND);
    mFootprintsValid = true;
}

// For the opaque composite (kFootprintRead)
void PostFxOGL::SetFootprintUniforms(Program& p) {
    glUniform1f(p.Loc("uFootprintsOn"), mFootprintsValid ? 1.0f : 0.0f);
    BindTexture(kUnitFootprints, mFootprintsValid ? mPressed.colors[0].id : 0);
    BindTexture(kUnitFootprintShade, mFootprintsValid ? mPressed.colors[1].id : 0);
}

} // namespace Fast

#endif
