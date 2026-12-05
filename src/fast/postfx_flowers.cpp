#include "fast/postfx_flowers.h"

#include <algorithm>
#include <chrono>

#include <spdlog/spdlog.h>

#include "fast/resource/type/Texture.h"
#include "ship/Context.h"
#include "ship/resource/ResourceManager.h"

namespace Fast {

namespace {

constexpr int kTexelBytes = 4;

// An image as RGBA8, top row first
struct Image {
    std::vector<uint8_t> rgba;
    uint32_t width = 0, height = 0;
};

// Texture packs' images are raw RGBA8 whatever their type; the game's own flowers are RGBA16 (5-5-5-1, big-endian)
bool Decode(const Fast::Texture& tex, Image& out) {
    const size_t texels = (size_t)tex.Width * tex.Height;
    if (tex.ImageData == nullptr || texels == 0) {
        return false;
    }
    out.width = tex.Width;
    out.height = tex.Height;
    out.rgba.resize(texels * kTexelBytes);
    if (tex.Type == TextureType::RGBA32bpp || (tex.Flags & TEX_FLAG_LOAD_AS_RAW) != 0) {
        if (tex.ImageDataSize < texels * kTexelBytes) {
            return false;
        }
        std::copy(tex.ImageData, tex.ImageData + texels * kTexelBytes, out.rgba.begin());
        return true;
    }
    if (tex.Type != TextureType::RGBA16bpp || tex.ImageDataSize < texels * 2) {
        return false;
    }
    for (size_t i = 0; i < texels; i++) {
        const uint16_t c = (uint16_t)(tex.ImageData[i * 2] << 8 | tex.ImageData[i * 2 + 1]);
        uint8_t* o = &out.rgba[i * kTexelBytes];
        o[0] = (uint8_t)(((c >> 11) & 0x1F) * 255 / 31);
        o[1] = (uint8_t)(((c >> 6) & 0x1F) * 255 / 31);
        o[2] = (uint8_t)(((c >> 1) & 0x1F) * 255 / 31);
        o[3] = (c & 1) != 0 ? 255 : 0;
    }
    return true;
}

// Clear texels take the color of the opaque ones beside them, a texel further out each round, so filtering and mip
// levels blend the image's edges with its own colors rather than the clear texels' black
void SpreadColorIntoClear(Image& image) {
    constexpr int kRounds = 16;
    const int w = (int)image.width, h = (int)image.height;
    std::vector<uint8_t> colored(image.rgba.size() / kTexelBytes);
    for (size_t i = 0; i < colored.size(); i++) {
        colored[i] = image.rgba[i * kTexelBytes + 3] > 0;
    }
    std::vector<size_t> found;
    for (int round = 0; round < kRounds; round++) {
        found.clear();
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                const size_t i = (size_t)y * w + x;
                if (colored[i]) {
                    continue;
                }
                int sum[3] = {}, n = 0;
                const int nx[4] = { x - 1, x + 1, x, x }, ny[4] = { y, y, y - 1, y + 1 };
                for (int k = 0; k < 4; k++) {
                    const size_t j = (size_t)ny[k] * w + nx[k];
                    if (nx[k] < 0 || nx[k] >= w || ny[k] < 0 || ny[k] >= h || !colored[j]) {
                        continue;
                    }
                    for (int c = 0; c < 3; c++) {
                        sum[c] += image.rgba[j * kTexelBytes + c];
                    }
                    n++;
                }
                if (n > 0) {
                    for (int c = 0; c < 3; c++) {
                        image.rgba[i * kTexelBytes + c] = (uint8_t)(sum[c] / n);
                    }
                    found.push_back(i);
                }
            }
        }
        if (found.empty()) {
            break;
        }
        for (size_t i : found) {
            colored[i] = 1;
        }
    }
}

// Copies an image into its tile of the atlas, scaled to the tile by its nearest texels
void CopyToTile(const Image& image, std::vector<uint8_t>& atlas, uint32_t atlasWidth, uint32_t tile, uint32_t tileWidth,
                uint32_t tileHeight) {
    for (uint32_t y = 0; y < tileHeight; y++) {
        const uint32_t sy = y * image.height / tileHeight;
        for (uint32_t x = 0; x < tileWidth; x++) {
            const uint32_t sx = x * image.width / tileWidth;
            const uint8_t* in = &image.rgba[((size_t)sy * image.width + sx) * kTexelBytes];
            uint8_t* out = &atlas[((size_t)y * atlasWidth + tile * tileWidth + x) * kTexelBytes];
            std::copy(in, in + kTexelBytes, out);
        }
    }
}

} // namespace

void PostFxFlowerImages::Update(const PostFxParams& params) {
    if (params.flowerTextures != mList || params.numFlowerTextures != mCount) {
        StartLoading(params);
    }
    if (mLoading.empty()) {
        return;
    }
    const bool ready = std::all_of(mLoading.begin(), mLoading.end(), [](const Loading& l) {
        return l.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    });
    if (ready) {
        BuildAtlas();
        mLoading.clear();
    }
}

void PostFxFlowerImages::StartLoading(const PostFxParams& params) {
    mList = params.flowerTextures;
    mCount = std::clamp(params.numFlowerTextures, 0, kPostFxMaxFlowers);
    mLoading.clear();
    auto resources = Ship::Context::GetRawInstance()->GetResourceManager();
    for (int32_t i = 0; mList != nullptr && i < mCount; i++) {
        mLoading.push_back(resources->LoadResourceAsync(mList[i] != nullptr ? mList[i] : "", false, BS::pr::low));
    }
}

// Flowers that don't load take a transparent tile, so the others keep their kinds
void PostFxFlowerImages::BuildAtlas() {
    std::vector<Image> images(mLoading.size());
    uint32_t tileWidth = 0, tileHeight = 0;
    for (size_t i = 0; i < mLoading.size(); i++) {
        auto tex = std::dynamic_pointer_cast<Fast::Texture>(mLoading[i].get());
        if (tex == nullptr || !Decode(*tex, images[i])) {
            SPDLOG_WARN("PostFx: flower {} has no image it can read", mList[i] != nullptr ? mList[i] : "");
            images[i] = {};
            continue;
        }
        SpreadColorIntoClear(images[i]);
        tileWidth = std::max(tileWidth, images[i].width);
        tileHeight = std::max(tileHeight, images[i].height);
    }
    if (tileWidth == 0) {
        mAtlas = {};
        return;
    }
    const uint32_t width = tileWidth * (uint32_t)images.size();
    mPixels.assign((size_t)width * tileHeight * kTexelBytes, 0);
    for (size_t i = 0; i < images.size(); i++) {
        if (!images[i].rgba.empty()) {
            CopyToTile(images[i], mPixels, width, (uint32_t)i, tileWidth, tileHeight);
        }
    }
    mAtlas = { mPixels.data(), width, tileHeight, (int)images.size(), mAtlas.version + 1 };
}

} // namespace Fast
