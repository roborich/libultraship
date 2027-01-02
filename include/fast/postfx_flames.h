#pragma once

#include <chrono>
#include <cstdint>
#include <string_view>
#include <vector>

#include "fast/postfx_frame.h"

namespace Fast {

// A corner of the card the game draws a flame on
struct PostFxFlameCorner {
    float world[3];
    float texel[2];
};

// The colors a flame's card is drawn with: near its middle and along its edges, and how solid it is
struct PostFxFlameTint {
    float core[3];
    float edge[3];
    float alpha;
};

// The game's flames, which post-fx draws itself. The game draws nearly all of them as one card with the same texture,
// in any size, place and color. This gathers them as they are drawn and knows each again the next frame, so that it
// keeps a pattern of its own and trails behind as it moves. The flames nothing else lights the room for get a light.
class PostFxFlameCapture {
  public:
    // drawable: whether flames are wanted and the backend can draw them in the game's place
    void BeginWorld(const PostFxParams& params, const float eye[3], bool drawable);
    void EndWorld();
    bool On() const {
        return mOn;
    }
    // Inline: it runs for every texture the game loads
    bool IsFlameTexture(std::string_view path) const {
        return mOn && path == mTexture;
    }

    // Takes a triangle of a flame's card. Its other one lies the same way and adds nothing.
    void Add(const PostFxFlameCorner tri[3], const PostFxFlameTint& tint);
    bool Pending() const {
        return !mRun.empty();
    }
    PostFxFlameRun Run() const {
        return { mRun.data(), mRun.size() };
    }
    void ClearRun() {
        mRun.clear();
    }

    // The flames this world has drawn so far
    PostFxFlameRun Seen() const {
        return { mSeen.data(), mSeen.size() };
    }
    // Adds the light of the flames last seen to the frame's, where none of its own lights shines from them
    void AddLights(PostFxPointLight lights[POSTFX_MAX_POINT_LIGHTS], int& count) const;
    // Seconds since the world before this one
    float Step() const {
        return mStep;
    }

  private:
    // A flame from one world to the next
    struct Known {
        PostFxFlame flame;
        float depth = 1.0f; // PostFxFlame::depth, eased
        float velocity[3];  // World units a second, eased
        float unseen;       // Seconds since a world last drew it
        bool seen;          // This world has drawn it
    };
    // A point a fire's light shines from
    struct Glow {
        float pos[3];
        float color[3];
        float size; // The height of its tallest flame
        float seed;
        float spread;     // 1 for a fire that shines from a few points, 0 from one alone, eased between
        float shadowNear; // PostFxPointLight::shadowNear
        float lit;        // Share of it that shows, which eases in and out as it comes and goes
    };

    Known& Recognize(const PostFxFlame& flame);
    void Follow(Known& known, const PostFxFlame& flame) const;
    void Lean(const Known& known, PostFxFlame& flame) const;
    void AdvanceClock();
    void EaseDepths();
    void ForgetUnseen();
    std::vector<Glow> FindGlows(const PostFxParams& params, const float eye[3]) const;
    void FollowGlows(const std::vector<Glow>& found);
    static void SortNearestFirst(std::vector<Glow>& glows, const float eye[3]);

    bool mOn = false;
    std::string_view mTexture;
    float mLightStrength = 0.0f;
    float mLightRange = 1.0f;
    float mBreeze[2] = {}; // The way the wind leans flames, x and z, as a share of their height
    std::chrono::steady_clock::time_point mClockAt;
    float mStep = 0.0f; // Seconds since the last world
    double mTime = 0.0; // Seconds of worlds drawn
    uint32_t mBorn = 0;
    std::vector<Known> mKnown;
    std::vector<PostFxFlame> mRun;
    std::vector<PostFxFlame> mSeen;
    std::vector<Glow> mGlows; // Nearest first
};

} // namespace Fast
