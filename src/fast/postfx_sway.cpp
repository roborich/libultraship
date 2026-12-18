#include "fast/postfx_sway.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

// A card whose corners lie closer than this down its texture shows too little of it to tell its root
constexpr float kMinCardSpan = 1e-3f;

// The wind at a root, carrying a point this far up a plant of this height
void SwayAt(float rootX, float rootZ, float up, float height, const PostFxWindState& wind, float strength,
            float out[3]) {
    float bend[3];
    PostFxWind(rootX, rootZ, wind, bend);
    const float reach = strength * height * up * up;
    for (int i = 0; i < 3; i++) {
        out[i] = bend[i] * reach;
    }
}

} // namespace

void PostFxModelSwayOffset(const PostFxSway& sway, const float model[4][4], const float world[3],
                           const PostFxWindState& wind, float strength, float out[3]) {
    // The model's origin, where the matrix moves it (N64 row-vector order)
    const float rootY = model[3][1];
    const float up = std::clamp((world[1] - rootY - sway.base) / sway.height, 0.0f, 1.0f);
    SwayAt(model[3][0], model[3][2], up, sway.height, wind, strength, out);
}

bool PostFxCardSwayOffsets(const float world[3][3], const float v[3], const PostFxWindState& wind, float strength,
                           float out[3][3]) {
    int top = 0, bottom = 0;
    for (int i = 1; i < 3; i++) {
        top = v[i] < v[top] ? i : top;
        bottom = v[i] > v[bottom] ? i : bottom;
    }
    const float span = v[bottom] - v[top];
    if (span < kMinCardSpan) {
        return false;
    }
    // The texture's bottom row is the root unless it lies higher in the world than its top
    const bool rootAtBottom = world[bottom][1] <= world[top][1];
    const float height = std::abs(world[top][1] - world[bottom][1]) / span;
    for (int i = 0; i < 3; i++) {
        const float down = std::clamp(v[i], 0.0f, 1.0f);
        const float up = rootAtBottom ? 1.0f - down : down;
        SwayAt(world[i][0], world[i][2], up, height, wind, strength, out[i]);
    }
    return true;
}

void PostFxPlantSway::BeginWorld(const PostFxParams& params, const PostFxWindState& wind) {
    mStrength = PostFxWantsSway(params.settings) ? params.settings.plantSwayWind : 0.0f;
    mWind = wind;
    mModel = {};
    UpdateTextures(params);
}

void PostFxPlantSway::EndWorld() {
    mStrength = 0.0f;
    mModel = {};
}

void PostFxPlantSway::BeginModel(const PostFxSway* sway) {
    mModel = sway != nullptr && sway->height > 0.0f ? *sway : PostFxSway{};
}

void PostFxPlantSway::EndModel() {
    mModel = {};
}

// The game keeps its list where it is, so it is only read again when the game hands over another
void PostFxPlantSway::UpdateTextures(const PostFxParams& params) {
    if (params.swayTextures == mTextureList && params.numSwayTextures == mTextureCount) {
        return;
    }
    mTextureList = params.swayTextures;
    mTextureCount = params.numSwayTextures;
    mTextures.clear();
    for (int32_t i = 0; mTextureList != nullptr && i < mTextureCount; i++) {
        if (mTextureList[i] != nullptr) {
            mTextures.emplace(mTextureList[i]);
        }
    }
}

} // namespace Fast
