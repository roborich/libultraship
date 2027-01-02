#pragma once

#include <vector>

#include "fast/postfx.h"

namespace Fast {

// Chooses which of the local lights that may cast shadows do, as only POSTFX_MAX_POINT_SHADOWS can at once: those that
// matter most to what the eye sees. A light's shadows fade in and out as it gains and loses its place among them.
class PostFxPointShadowPicker {
  public:
    // step: seconds since the last world
    void BeginWorld(const PostFxPointLight* lights, int count, const float eye[3], const float player[3], float step);
    // Marks the chosen among the same lights, in the same order
    void Mark(PostFxPointLight* lights, int count) const;

  private:
    struct Place {
        int light; // Its index this world, -1 once it is gone
        float pos[3];
        float shown;
        bool wanted;
    };

    void FindAgain(const PostFxPointLight* lights, int count);
    int PlaceOf(int light) const;

    std::vector<Place> mPlaces;
};

} // namespace Fast
