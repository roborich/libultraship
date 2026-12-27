#pragma once

#include <array>
#include <chrono>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "fast/postfx_fountain.h"
#include "fast/postfx_frame.h"

namespace Fast {

// World units from a point to the line where a waterfall lands
float PostFxDistanceToImpact(const PostFxFallImpact& impact, const float point[3]);

// The game's waterfalls, which post-fx draws itself. The game draws each as a sheet of a few translucent triangles with
// a scrolling texture it names. This gathers them as they are drawn, works out how far the water has fallen at each
// corner, and finds where each fall lands. Where one runs out flat over a water box, as rapids do, the triangle
// is left to the water, whose surface churns there instead.
class PostFxFallCapture {
  public:
    struct Vec {
        float x, y, z;
    };

    // Where a fall ends: in a water box, or on the ground at its lowest corner
    struct Foot {
        bool inWater;
        float y;
        float drop;                      // World units from the fall's top down to it
        const PostFxFallVertex* highest; // The fall's top corner
    };

    // drawable: whether falls are wanted and the backend can draw them in the game's place
    void BeginWorld(const PostFxParams& params, const float eye[3], bool drawable);
    void EndWorld();
    bool On() const {
        return mOn;
    }
    // Inline: it runs for every texture the game loads. The water asks too, to leave rapids to the game without falls.
    bool IsFallTexture(std::string_view path) const {
        return (mOn || mWaterOn) && mTextures.find(path) != mTextures.end();
    }

    // Takes a triangle drawn with a fall's texture. False where it is left to the game's water, as rapids are,
    // which lie flat.
    // room: it is part of a room rather than an actor's.
    bool Add(const PostFxFallCorner tri[3], bool room);
    // Whether a room's triangle stands inside a fountain, whose own jet is drawn in its place
    bool InsideFountain(const float* const world[3]) const;
    bool Pending() const {
        return !mTris.empty();
    }
    // Lays out the falls gathered so far for drawing, and notes where they land
    PostFxFallRun BuildRun();
    void ClearRun();

    // Where this scene's falls land, those seen lately
    const std::vector<PostFxFallImpact>& Impacts() const {
        return mImpacts;
    }

  private:
    struct PathHash {
        using is_transparent = void;
        size_t operator()(std::string_view path) const {
            return std::hash<std::string_view>()(path);
        }
    };
    struct Tri {
        PostFxFallCorner corners[3];
        bool room;
    };
    // A line across a strip at a texel v, and the world units it lies down the strip
    struct Level {
        float v;
        float along;
    };
    struct StripShape {
        float top;   // World height of its highest corner
        float minU;  // The texel its first side lies at
        float perU;  // World units a texel spans across it
        float width; // World units across it
    };
    struct ImpactAge {
        double seen; // When it was last drawn, on mClock
        bool room;
    };

    void UpdateTextures(const PostFxParams& params);
    void AdvanceClock();
    void ForgetOldImpacts(const float eye[3]);
    std::vector<Level> StripLevels(const std::vector<int>& strips, int strip) const;
    StripShape ShapeOf(const std::vector<int>& strips, int strip) const;
    std::vector<float> FallTops(const std::vector<int>& falls) const;
    void LayOutStrips(const std::vector<int>& strips, const std::vector<int>& falls);
    void LayOutStrip(const std::vector<int>& strips, int strip, float fallTop);
    std::vector<PostFxFallCorner> CornersOf(const std::vector<int>& falls, int fall) const;
    std::vector<int> TakeFountains();
    void NoteFountain(const PostFxFountain& fountain, bool room);
    void AddFountains();
    void SplitBatches();
    void SinkFeet(float depth);
    Vec LeanOf(const std::vector<int>& falls, int fall) const;
    float HollowSide(const std::vector<int>& falls, int fall) const;
    Vec FacingOf(size_t tri, const Vec& lean, float hollow, float dry) const;
    void FaceOutward(const std::vector<int>& falls);
    Foot FootOf(const std::vector<int>& falls, int fall) const;
    void FindImpacts(const std::vector<int>& falls);
    void FindLips();
    void NoteImpact(const PostFxFallImpact& impact, bool room);
    void NoteRapids(const PostFxFallCorner tri[3]);
    bool WaterAt(float x, float y, float z) const;
    float DrySide(const float* const world[3]) const;
    const PostFxWaterPlane* PlaneUnder(float x, float z, float lowest, float highest) const;

    bool mOn = false;
    bool mWaterOn = false;                     // The water's own surface is drawn, which churns where falls land
    bool mUnderwater = false;                  // The camera is under water
    const char* const* mTextureList = nullptr; // The list mTextures was made from
    int32_t mTextureCount = 0;
    std::unordered_set<std::string, PathHash, std::equal_to<>> mTextures;
    int mNumPlanes = 0;
    PostFxWaterPlane mPlanes[POSTFX_MAX_WATER_PLANES] = {};
    double mClock = 0.0; // Seconds of worlds drawn
    std::chrono::steady_clock::time_point mClockAt;
    uint32_t mFloorsVersion = 0;
    std::vector<Tri> mTris;
    std::vector<PostFxFallVertex> mVerts;
    std::vector<PostFxFallBatch> mBatches;
    std::vector<PostFxFallImpact> mImpacts;
    std::vector<ImpactAge> mImpactAges; // Of mImpacts
    // The room's flat triangles drawn with a fall's texture, three corners each: the rapids' true outline, which their
    // water box only surrounds. Kept from one world to the next, as falls may draw before them.
    std::vector<std::array<float, 9>> mRapids;
    std::vector<PostFxFountain> mFountains;    // Those the scene's rooms have drawn, whose jets draw before them
    std::vector<PostFxFountain> mRunFountains; // Those in this run
    float mEye[3] = {};
};

} // namespace Fast
