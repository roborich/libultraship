#include "fast/postfx_water.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

// How far the game's water triangles may lie from their box's surface, and tilt across it, in world units
constexpr float kLevelTolerance = 2.0f;
constexpr float kFlatTolerance = 0.5f;

} // namespace

void PostFxWaterCapture::BeginWorld(const PostFxParams& params, const float eye[3], bool drawable) {
    mOn = drawable && PostFxWantsWater(params);
    if (params.floorsVersion != mFloorsVersion) {
        mTextures.clear();
        mFloorsVersion = params.floorsVersion;
    }
    mNumPlanes = std::clamp(params.numWaterPlanes, 0, POSTFX_MAX_WATER_PLANES);
    std::copy(params.waterPlanes, params.waterPlanes + mNumPlanes, mPlanes);
    std::copy(eye, eye + 3, mEye);
    mFromBelow = PostFxWantsUnderwater(params);
    ClearRun();
}

void PostFxWaterCapture::EndWorld() {
    mOn = false;
}

// The box whose surface lies at y, preferring one reaching over (x, z); -1 if none does
int PostFxWaterCapture::PlaneAtLevel(float y, float x, float z, bool& inside) const {
    int found = -1;
    inside = false;
    for (int i = 0; i < mNumPlanes; i++) {
        const PostFxWaterPlane& p = mPlanes[i];
        if (std::fabs(y - p.y) > kLevelTolerance) {
            continue;
        }
        if (x >= p.minX - 1.0f && x <= p.maxX + 1.0f && z >= p.minZ - 1.0f && z <= p.maxZ + 1.0f) {
            inside = true;
            return i;
        }
        if (found < 0) {
            found = i;
        }
    }
    return found;
}

bool PostFxWaterCapture::Matches(const float v1[3], const float v2[3], const float v3[3], const void* texture,
                                 float& waveScale) {
    float lo = std::min({ v1[1], v2[1], v3[1] });
    float hi = std::max({ v1[1], v2[1], v3[1] });
    if (hi - lo > kFlatTolerance) {
        return false;
    }
    float x = (v1[0] + v2[0] + v3[0]) / 3.0f;
    float z = (v1[2] + v2[2] + v3[2]) / 3.0f;
    bool inside;
    int plane = PlaneAtLevel(lo, x, z, inside);
    if (plane < 0) {
        return false;
    }
    if (inside) {
        mTextures.insert(texture);
    } else if (mTextures.count(texture) == 0) {
        return false;
    }
    // Water above the eye is only drawn from the water beneath it
    if (mEye[1] < mPlanes[plane].y && !(mFromBelow && PostFxUnderPlane(mPlanes[plane], mEye))) {
        return false;
    }
    waveScale = PostFxWaveScale(mPlanes[plane]);
    return true;
}

// A triangle lies above or below the eye as a whole, though its corners may lie a little to either side of it
void PostFxWaterCapture::Add(const PostFxWaterMaterial& material, const PostFxWaterVertex tri[3]) {
    bool above = (tri[0].world[1] + tri[1].world[1] + tri[2].world[1]) / 3.0f > mEye[1];
    if (mBatches.empty() || !(mBatches.back().material == material) || mBatches.back().aboveEye != above) {
        mBatches.push_back({ material, above, mVerts.size(), 0 });
    }
    mVerts.insert(mVerts.end(), tri, tri + 3);
    mBatches.back().vertCount += 3;
}

PostFxWaterRun PostFxWaterCapture::Run() const {
    return { mVerts.data(), mVerts.size(), mBatches.data(), mBatches.size() };
}

void PostFxWaterCapture::ClearRun() {
    mVerts.clear();
    mBatches.clear();
}

} // namespace Fast
