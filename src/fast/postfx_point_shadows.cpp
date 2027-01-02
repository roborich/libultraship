#include "fast/postfx_point_shadows.h"

#include <algorithm>
#include <cmath>

#include "fast/postfx_frame.h"

namespace Fast {

namespace {

constexpr float kFadeSeconds = 0.25f;
constexpr float kSameLight = 150.0f; // World units a light may move between worlds and still be known
constexpr float kKeepsPlace = 1.3f;  // How many times as much another has to matter to take a light's place

float Distance(const float a[3], const float b[3]) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

// How strongly a light falls on a point, as PointFalloff
float LightOn(const PostFxPointLight& light, const float at[3]) {
    const float distance = Distance(light.pos, at), reach = std::max(PostFxPointReach(light), 1.0f);
    const float window = std::max(1.0f - std::pow(distance / reach, 4.0f), 0.0f);
    const float radius = std::max(light.radius, 1.0f);
    return radius * radius / (distance * distance + radius * radius) * window * window;
}

// The lights that fall on Link and on the eye matter most, then those nearest to the eye
float Weight(const PostFxPointLight& light, const float eye[3], const float player[3]) {
    const float brightness = std::max({ light.color[0], light.color[1], light.color[2] });
    const float seen = std::max(LightOn(light, player), LightOn(light, eye) * 0.5f);
    const float reach = PostFxPointReach(light);
    return brightness * (seen + 0.05f * reach / (reach + Distance(light.pos, eye)));
}

} // namespace

// Each place's light among this world's, or -1
void PostFxPointShadowPicker::FindAgain(const PostFxPointLight* lights, int count) {
    for (Place& place : mPlaces) {
        place.light = -1;
    }
    for (Place& place : mPlaces) {
        float nearest = kSameLight;
        for (int i = 0; i < count; i++) {
            const float distance = Distance(lights[i].pos, place.pos);
            if (lights[i].castsShadow && distance < nearest && PlaceOf(i) < 0) {
                nearest = distance;
                place.light = i;
            }
        }
    }
    mPlaces.erase(std::remove_if(mPlaces.begin(), mPlaces.end(), [](const Place& p) { return p.light < 0; }),
                  mPlaces.end());
}

int PostFxPointShadowPicker::PlaceOf(int light) const {
    const auto place =
        std::find_if(mPlaces.begin(), mPlaces.end(), [light](const Place& p) { return p.light == light; });
    return place == mPlaces.end() ? -1 : (int)(place - mPlaces.begin());
}

void PostFxPointShadowPicker::BeginWorld(const PostFxPointLight* lights, int count, const float eye[3],
                                         const float player[3], float step) {
    FindAgain(lights, count);
    std::vector<std::pair<float, int>> ranked;
    for (int i = 0; i < count; i++) {
        if (lights[i].castsShadow) {
            ranked.push_back({ Weight(lights[i], eye, player) * (PlaceOf(i) >= 0 ? kKeepsPlace : 1.0f), i });
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    ranked.resize(std::min(ranked.size(), (size_t)POSTFX_MAX_POINT_SHADOWS));

    for (Place& place : mPlaces) {
        place.wanted =
            std::any_of(ranked.begin(), ranked.end(), [&](const auto& r) { return r.second == place.light; });
        place.shown = std::clamp(place.shown + (place.wanted ? step : -step) / kFadeSeconds, 0.0f, 1.0f);
        std::copy(lights[place.light].pos, lights[place.light].pos + 3, place.pos);
    }
    mPlaces.erase(
        std::remove_if(mPlaces.begin(), mPlaces.end(), [](const Place& p) { return !p.wanted && p.shown <= 0.0f; }),
        mPlaces.end());
    // A scene's first lights cast theirs at once, and so does a sudden one, which blinds too much to show another's go
    const bool first = mPlaces.empty();
    for (const auto& [weight, i] : ranked) {
        if (PlaceOf(i) >= 0) {
            continue;
        }
        if (lights[i].sudden && mPlaces.size() == POSTFX_MAX_POINT_SHADOWS) {
            mPlaces.erase(std::find_if(mPlaces.begin(), mPlaces.end(), [](const Place& p) { return !p.wanted; }));
        }
        if (mPlaces.size() < POSTFX_MAX_POINT_SHADOWS) {
            const float* pos = lights[i].pos;
            mPlaces.push_back({ i, { pos[0], pos[1], pos[2] }, first || lights[i].sudden ? 1.0f : 0.0f, true });
        }
    }
}

void PostFxPointShadowPicker::Mark(PostFxPointLight* lights, int count) const {
    for (int i = 0; i < count; i++) {
        const int place = PlaceOf(i);
        lights[i].shadowShown = place >= 0 ? mPlaces[place].shown : 0.0f;
        lights[i].castsShadow = lights[i].shadowShown > 0.0f;
    }
}

} // namespace Fast
