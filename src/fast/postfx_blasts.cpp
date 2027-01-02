#include "fast/postfx_blasts.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

constexpr float kTick = 0.05f;          // Seconds
constexpr float kLightPerRadius = 3.0f; // The light's radius for each of the blast's
constexpr float kLightHeight = 0.35f;   // Of its radius, above its middle, so that the ground around it is lit
constexpr float kDimmest = 0.02f;       // Of its light, below which it is out

// Blinding for an instant, then as bright as the fire that is left
float Brightness(const PostFxBlast& blast) {
    const float faded = std::clamp((blast.life - blast.age) / (blast.life * 0.3f), 0.0f, 1.0f);
    return (1.6f * std::exp(-14.0f * blast.age) + 1.1f * std::exp(-3.5f * blast.age)) * faded * blast.light;
}

PostFxPointLight LightOf(const PostFxBlast& blast) {
    PostFxPointLight light{};
    const float bright = Brightness(blast);
    for (int i = 0; i < 3; i++) {
        light.pos[i] = light.prevPos[i] = blast.pos[i] + (i == 1 ? blast.radius * kLightHeight : 0.0f);
        light.color[i] = light.prevColor[i] = (blast.core[i] * 0.6f + blast.edge[i] * 0.4f) * bright;
    }
    light.radius = light.prevRadius = blast.radius * kLightPerRadius;
    light.range = blast.lightRange;
    light.halo = 0.6f;
    light.castsShadow = 1;
    light.sudden = 1;
    light.ofFlame = 1;
    return light;
}

} // namespace

void PostFxBlastTracker::BeginWorld(float step) {
    mStep = step;
    mKnown.erase(std::remove_if(mKnown.begin(), mKnown.end(), [](const Known& k) { return !k.seen; }), mKnown.end());
    mLights.clear();
    for (Known& k : mKnown) {
        k.seen = false;
        if (Brightness(k.blast) > kDimmest) {
            mLights.push_back(LightOf(k.blast));
        }
    }
}

PostFxBlast PostFxBlastTracker::Follow(const PostFxBlast& blast) {
    auto known = std::find_if(mKnown.begin(), mKnown.end(), [&](const Known& k) { return k.blast.key == blast.key; });
    PostFxBlast now = blast;
    // One that went back in time is another, in the same place in memory
    if (known != mKnown.end() && known->blast.age < blast.age + 1.5f * kTick) {
        // Within the tick the game is in
        now.age = std::clamp(known->blast.age + (known->seen ? 0.0f : mStep), blast.age, blast.age + kTick);
        now.seed = known->blast.seed; // The game's follows its place, which moves
    }
    for (int i = 0; i < 3; i++) {
        now.pos[i] += blast.velocity[i] * (now.age - blast.age);
    }
    if (known == mKnown.end()) {
        mKnown.push_back({ now, true });
    } else {
        *known = { now, true };
    }
    return now;
}

void PostFxBlastTracker::AddLights(PostFxPointLight lights[POSTFX_MAX_POINT_LIGHTS], int& count) const {
    for (size_t i = 0; i < mLights.size() && i < POSTFX_MAX_POINT_LIGHTS; i++) {
        if (count < POSTFX_MAX_POINT_LIGHTS) {
            lights[count++] = mLights[i];
        } else {
            lights[POSTFX_MAX_POINT_LIGHTS - 1 - i] = mLights[i];
        }
    }
}

} // namespace Fast
