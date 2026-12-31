#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace Fast {

struct LoadedVertex;

// Finds the shading color of what lies along a ray through the world: its vertices' own color, as the game lights or
// paints them, without its texture. It looks at a world's triangles as they are drawn, only when asked to.
class PostFxShadePick {
  public:
    // Asks the next world drawn, once
    void Request(const float origin[3], const float dir[3]);
    // What the last world asked found, empty where the ray met nothing
    const std::optional<std::array<float, 3>>& Found() const {
        return mFound;
    }

    void BeginWorld();
    void EndWorld();
    // This world was asked
    bool On() const {
        return mOn;
    }
    // An opaque triangle of the world. backCulled: only seen from its front.
    void Test(const LoadedVertex& v1, const LoadedVertex& v2, const LoadedVertex& v3, bool backCulled);

  private:
    bool mRequested = false;
    bool mOn = false;
    float mOrigin[3] = {};
    float mDir[3] = {};
    float mNearest = 0.0f; // In lengths of mDir
    std::optional<std::array<float, 3>> mSeen, mFound;
};

} // namespace Fast
