#include "fast/postfx_pick.h"

#include "fast/interpreter.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Fast {

namespace {

float Dot(const float a[3], const float b[3]) {
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

void Cross(const float a[3], const float b[3], float out[3]) {
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

void Sub(const float a[3], const float b[3], float out[3]) {
    for (int i = 0; i < 3; i++) {
        out[i] = a[i] - b[i];
    }
}

// Where a ray meets a triangle: how far along it, and the shares of the second and third corner there
struct RayHit {
    float along, u, v;
};

std::optional<RayHit> MeetTriangle(const float origin[3], const float dir[3], const LoadedVertex& v1,
                                   const LoadedVertex& v2, const LoadedVertex& v3, bool backCulled) {
    float a[3], b[3], p[3], from[3], q[3];
    Sub(v2.world, v1.world, a);
    Sub(v3.world, v1.world, b);
    Cross(dir, b, p);
    // Above 0 for a triangle whose front, which turns counter-clockwise, faces the ray
    float det = Dot(a, p);
    if (backCulled ? det <= 0.0f : det == 0.0f) {
        return std::nullopt;
    }
    Sub(origin, v1.world, from);
    Cross(from, a, q);
    RayHit hit = { Dot(b, q) / det, Dot(from, p) / det, Dot(dir, q) / det };
    if (hit.along <= 0.0f || hit.u < 0.0f || hit.v < 0.0f || hit.u + hit.v > 1.0f) {
        return std::nullopt;
    }
    return hit;
}

} // namespace

void PostFxShadePick::Request(const float origin[3], const float dir[3]) {
    std::copy_n(origin, 3, mOrigin);
    std::copy_n(dir, 3, mDir);
    mRequested = true;
}

void PostFxShadePick::BeginWorld() {
    mOn = mRequested;
    mRequested = false;
    mNearest = std::numeric_limits<float>::max();
    mSeen.reset();
}

void PostFxShadePick::EndWorld() {
    if (mOn) {
        mFound = mSeen;
    }
    mOn = false;
}

void PostFxShadePick::Test(const LoadedVertex& v1, const LoadedVertex& v2, const LoadedVertex& v3, bool backCulled) {
    std::optional<RayHit> hit = MeetTriangle(mOrigin, mDir, v1, v2, v3, backCulled);
    if (!hit || hit->along >= mNearest) {
        return;
    }
    mNearest = hit->along;
    auto shade = [&](uint8_t c1, uint8_t c2, uint8_t c3) {
        return (c1 * (1.0f - hit->u - hit->v) + c2 * hit->u + c3 * hit->v) / 255.0f;
    };
    mSeen = { shade(v1.color.r, v2.color.r, v3.color.r), shade(v1.color.g, v2.color.g, v3.color.g),
              shade(v1.color.b, v2.color.b, v3.color.b) };
}

} // namespace Fast
