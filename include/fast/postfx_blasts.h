#pragma once

#include <vector>

#include "fast/postfx_frame.h"

namespace Fast {

// The explosions the world draws. The game ages them a tick at a time; this carries each one's age on between ticks,
// and keeps the lights they shine with.
class PostFxBlastTracker {
  public:
    // step: seconds since the last world
    void BeginWorld(float step);
    // The blast as it stands now. Seen this way it shines in the next world's light.
    PostFxBlast Follow(const PostFxBlast& blast);
    // Adds their light to the frame's, in place of the last of them where there is no room. The same all through a
    // world.
    void AddLights(PostFxPointLight lights[POSTFX_MAX_POINT_LIGHTS], int& count) const;

  private:
    struct Known {
        PostFxBlast blast; // Aged to now
        bool seen;
    };

    std::vector<Known> mKnown;
    std::vector<PostFxPointLight> mLights;
    float mStep = 0.0f;
};

} // namespace Fast
