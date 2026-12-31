#pragma once

#include <array>
#include <utility>
#include <vector>

#include "fast/postfx_frame.h"

namespace Fast {

struct PostFxCutoutVertex {
    float world[3];
    float u, v;
    float clampU, clampV; // The emulated clamp bound on each axis, 0 where it isn't clamped
};

// What the interpreter gathers for post-fx while the world draws, between its G_POSTFX markers: world-space shadow
// casters, the ground grass grows from, and whether the opaque world is filling the G-buffer with lit models' normals
// and texture packs' material maps.
class PostFxCapture {
  public:
    // Nothing carries over from one frame's display list to the next, or past a world left open
    void ResetFrame();
    void BeginWorld(const PostFxParams& params, PostFxCaps caps, const float eye[3]);
    // Closes the caster capture; the casters stay readable until the next BeginWorld
    void EndOpaque();
    // Closes the ground capture, which runs on past the opaque world for the ground's translucent overlays
    void EndWorld();

    bool CapturingCasters() const {
        return mCapturingCasters;
    }
    bool InOpaqueWorld() const {
        return mOpaqueWorld;
    }
    // Whether a matrix is one of the camera-facing ones the game named. What they draw turns with the camera, so it
    // can't cast a stable point light shadow.
    // Inline: it runs for every matrix the game loads
    bool IsBillboardMatrix(const void* addr) const {
        const uint8_t* bytes = (const uint8_t*)addr;
        return mCapturingCasters && bytes >= mBillboardMtx && bytes < mBillboardMtx + mBillboardMtxBytes;
    }

    // Whether a matrix is the one the game draws its rooms with, while the ground or the water surfaces are captured
    // or the rooms' plant cards sway
    bool IsGroundMatrix(const void* addr, bool swayingCards) const {
        return (mCapturingGround || mFindingWater || swayingCards) && addr == mGroundMtx;
    }
    bool CapturingGround() const {
        return mCapturingGround;
    }
    // The placed plants this world grows (kPostFxWallMoss, ...)
    uint8_t PlacedPlants() const {
        return mPlacedPlants;
    }
    uint8_t ActorPlants() const {
        return mActorPlants;
    }
    // Ground beyond the ground map isn't kept, but for what grows ice crystals within theirs, nor walls beyond the
    // reach of the plants that grow on them
    bool GroundInReach(const float v1[3], const float v2[3], const float v3[3]) const;
    bool IceGroundInReach(const float v1[3], const float v2[3], const float v3[3]) const;
    bool WallInReach(const float v1[3], const float v2[3], const float v3[3]) const;

    void AddCaster(const float v1[3], const float v2[3], const float v3[3], bool billboard);
    void AddCutout(uint32_t textureId, bool billboard, const PostFxCutoutVertex tri[3]);
    void AddGround(const PostFxGroundMaterial& material, const PostFxGroundVertex tri[3]);
    // A wall, or any other surface that doesn't face up, whose growth maps grow moss
    void AddWall(const PostFxGroundMaterial& material, const PostFxGroundVertex tri[3]);

    // Lit models write their normals to the G-buffer for the lighting that turns with the surface
    bool SurfaceNormalsOn() const {
        return mSurfaceNormals;
    }
    // Material maps: which kinds are on, and whether the G-buffer targets they draw into should be drawn this frame.
    // They cost every opaque pixel two more writes, so they are only wanted while maps are on screen: from the frame
    // after one is first drawn until a while after the last.
    bool MaterialMapsOn() const {
        return mNormalMaps || mSpecularMaps;
    }
    bool NormalMapsOn() const {
        return mNormalMaps;
    }
    bool SpecularMapsOn() const {
        return mSpecularMaps;
    }
    bool ParallaxOn() const {
        return mParallax;
    }
    bool WantsMaterialMapTargets() const {
        return MaterialMapsOn() && mFramesWithoutMaterialMaps < kMaterialMapLingerFrames;
    }
    bool WantsGBuffer() const {
        return mSurfaceNormals || WantsMaterialMapTargets();
    }
    void NoteMaterialMapDrawn(bool specular);

    const float* Eye() const {
        return mEye;
    }
    // The casters and material map use of the world just drawn. The frame points into this object.
    void FillFrame(PostFxFrame& frame) const;

  private:
    struct GroundList {
        std::vector<float> verts; // kPostFxGroundVertexFloats per vertex
        std::vector<PostFxGroundBatch> batches;

        void Clear();
        void Add(const PostFxGroundMaterial& material, const PostFxGroundVertex tri[3]);
    };

    struct CasterList {
        std::vector<float> verts;
        std::vector<PostFxCasterChunk> chunks;

        void Clear();
        void Add(const float v1[3], const float v2[3], const float v3[3]);
        void Append(const CasterList& other);
    };

    void SortCutoutsByTexture();

    static constexpr int kMaterialMapLingerFrames = 60;

    bool mCapturingCasters = false;
    bool mCapturingGround = false;
    bool mFindingWater = false;
    bool mOpaqueWorld = false;
    bool mSurfaceNormals = false;
    bool mNormalMaps = false;
    bool mSpecularMaps = false;
    bool mParallax = false;
    bool mMaterialMapsDrawn = false;
    bool mSpecularMapsDrawn = false;
    int mFramesWithoutMaterialMaps = kMaterialMapLingerFrames;
    float mEye[3] = {};

    const uint8_t* mBillboardMtx = nullptr;
    size_t mBillboardMtxBytes = 0;
    const void* mGroundMtx = nullptr;
    float mGroundReach = 0.0f;
    float mIceGroundReach = 0.0f;
    std::array<float, 3> mGroundCenter = {}; // The ground map's
    float mWallReach = 0.0f;
    uint8_t mPlacedPlants = 0;
    uint8_t mActorPlants = 0; // ...that grow on actors

    CasterList mCasters;          // Solid casters; billboards join them when the capture ends
    CasterList mBillboardCasters; // Solid casters drawn with a camera-facing matrix
    size_t mPointCasterChunkCount = 0;
    std::vector<float> mCutoutVerts; // kPostFxCutoutVertexFloats per vertex
    std::vector<PostFxCutoutBatch> mCutoutBatches;
    std::vector<std::pair<uint32_t, size_t>> mCutoutOrder; // Texture and index of each batch, kept for its capacity
    std::vector<float> mSortedCutoutVerts;
    std::vector<PostFxCutoutBatch> mSortedCutoutBatches;
    // The ground this world draws. Its overlays draw after the opaque world.
    GroundList mGround;
    GroundList mWalls;
};

// Sets the frame's camera from the world-to-clip matrix the geometry was drawn with. False if it can't be inverted.
bool PostFxSetView(PostFxFrame& frame, const float viewProj[4][4]);

// Lights and beams move once per game tick, so they are blended like the interpolated geometry they light: t = 0 is
// the last tick, 1 the current one
void PostFxInterpolatePointLights(PostFxFrame& frame, const PostFxParams& params, float t);
void PostFxInterpolateBeams(PostFxFrame& frame, const PostFxParams& params, float t);

} // namespace Fast
