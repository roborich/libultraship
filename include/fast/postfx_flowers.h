#pragma once

#include <future>
#include <memory>
#include <vector>

#include "fast/postfx_frame.h"

namespace Ship {
class IResource;
}

namespace Fast {

// The images of the flowers the game names, loaded from its archives (a texture pack's first) in the background and
// laid side by side in one atlas, each scaled to the largest's size
class PostFxFlowerImages {
  public:
    // Starts loading the params' flowers when the game names others, and builds the atlas once they have loaded
    void Update(const PostFxParams& params);
    // Null until the atlas is built, and where none of the flowers load
    const PostFxFlowerAtlas* Atlas() const {
        return mAtlas.count > 0 ? &mAtlas : nullptr;
    }

  private:
    using Loading = std::shared_future<std::shared_ptr<Ship::IResource>>;

    void StartLoading(const PostFxParams& params);
    void BuildAtlas();

    const char* const* mList = nullptr; // The list mLoading was started from
    int32_t mCount = 0;
    std::vector<Loading> mLoading;
    std::vector<uint8_t> mPixels;
    PostFxFlowerAtlas mAtlas = {};
};

} // namespace Fast
