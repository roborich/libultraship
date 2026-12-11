#pragma once

#include <unordered_set>
#include <vector>

#include "fast/postfx_frame.h"

namespace Fast {

// The game's water surfaces, which post-fx draws itself. The game draws each as a few large translucent room
// triangles lying flat on a water box's surface. This finds them as they are drawn and gathers each run of them, which
// the backend draws its own surface over in their place. Water seen from below is left to the game, but for the water
// the eye is in while the view under water is drawn.
class PostFxWaterCapture {
  public:
    // drawable: whether the backend can draw the water in the game's place
    void BeginWorld(const PostFxParams& params, const float eye[3], bool drawable);
    void EndWorld();
    bool On() const {
        return mOn;
    }

    // Whether a flat triangle lies on a water box's surface, or on the same level as one with a texture already found
    // on a box: water often runs on past its box. waveScale is the box's.
    bool Matches(const float v1[3], const float v2[3], const float v3[3], const void* texture, float& waveScale);

    void Add(const PostFxWaterMaterial& material, const PostFxWaterVertex tri[3]);
    bool Pending() const {
        return !mBatches.empty();
    }
    PostFxWaterRun Run() const;
    void ClearRun();

  private:
    int PlaneAtLevel(float y, float x, float z, bool& inside) const;

    bool mOn = false;
    bool mFromBelow = false; // The view under water is drawn
    float mEye[3] = {};
    int mNumPlanes = 0;
    PostFxWaterPlane mPlanes[POSTFX_MAX_WATER_PLANES] = {};
    // Textures of the triangles found on a box. Kept from world to world, since the triangles past a box may come
    // first, until the scene changes.
    std::unordered_set<const void*> mTextures;
    uint32_t mFloorsVersion = 0;
    std::vector<PostFxWaterVertex> mVerts;
    std::vector<PostFxWaterBatch> mBatches;
};

} // namespace Fast
