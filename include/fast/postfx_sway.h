#pragma once

#include <string>
#include <string_view>
#include <unordered_set>

#include "fast/postfx_frame.h"

namespace Fast {

// How far the wind carries a vertex of a plant model the game draws, drawn with this model matrix (its origin the
// plant's root) at this world position: its share of the way up the plant, squared, of the wind at its root
void PostFxModelSwayOffset(const PostFxSway& sway, const float model[4][4], const float world[3],
                           const PostFxWindState& wind, float strength, float out[3]);

// The same for each corner of a triangle of an upright card a plant's texture is drawn on, from where each corner lies
// down the texture (v, 0 at its top row and 1 at its bottom). The card's root is the texture's edge lower in the world.
// False for a triangle that doesn't show the texture's height (all its corners at one v).
bool PostFxCardSwayOffsets(const float world[3][3], const float v[3], const PostFxWindState& wind, float strength,
                           float out[3][3]);

// The game's own plants, swaying in the plants' wind: models it draws between sway markers, and the cards of the
// textures it names
class PostFxPlantSway {
  public:
    void BeginWorld(const PostFxParams& params, const PostFxWindState& wind);
    void EndWorld();
    void BeginModel(const PostFxSway* sway);
    void EndModel();

    bool On() const {
        return mStrength > 0.0f;
    }
    bool SwaysModel() const {
        return On() && mModel.height > 0.0f;
    }
    bool SwaysCards() const {
        return On() && !mTextures.empty();
    }
    // Inline: it runs for every texture the game loads
    bool IsSwayTexture(std::string_view path) const {
        return SwaysCards() && mTextures.find(path) != mTextures.end();
    }
    void ModelOffset(const float model[4][4], const float world[3], float out[3]) const {
        PostFxModelSwayOffset(mModel, model, world, mWind, mStrength, out);
    }
    bool CardOffsets(const float world[3][3], const float v[3], float out[3][3]) const {
        return PostFxCardSwayOffsets(world, v, mWind, mStrength, out);
    }

  private:
    struct PathHash {
        using is_transparent = void;
        size_t operator()(std::string_view path) const {
            return std::hash<std::string_view>()(path);
        }
    };

    void UpdateTextures(const PostFxParams& params);

    float mStrength = 0.0f;
    PostFxWindState mWind;
    PostFxSway mModel = {};
    const char* const* mTextureList = nullptr; // The list mTextures was made from
    int32_t mTextureCount = 0;
    std::unordered_set<std::string, PathHash, std::equal_to<>> mTextures;
};

} // namespace Fast
