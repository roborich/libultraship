#include "fast/material_maps.h"

#include <algorithm>
#include <array>
#include <chrono>

#include <spdlog/spdlog.h>

#include "ship/Context.h"
#include "ship/resource/ResourceManager.h"

namespace Fast {

namespace {

constexpr uint8_t kFirstMetal = 230;     // LabPBR F0 values from here up name metals
constexpr uint8_t kFirstSubsurface = 65; // LabPBR blue values from here up are subsurface scattering
constexpr uint8_t kNoEmission = 255;     // LabPBR alpha for "does not glow"
constexpr uint32_t kTexelBytes = 4;

using Block = std::array<const uint8_t*, 4>;

uint8_t Average(const Block& block, int channel) {
    int sum = 0;
    for (const uint8_t* texel : block) {
        sum += texel[channel];
    }
    return (uint8_t)((sum + 2) / 4);
}

// The average of the texels on the side of `split` that most of the block is on. Ties go to the high side.
uint8_t AverageOfMajority(const Block& block, int channel, uint8_t split) {
    int high = 0, highSum = 0, lowSum = 0;
    for (const uint8_t* texel : block) {
        if (texel[channel] >= split) {
            high++;
            highSum += texel[channel];
        } else {
            lowSum += texel[channel];
        }
    }
    if (high >= 2) {
        return (uint8_t)((highSum + high / 2) / high);
    }
    return (uint8_t)((lowSum + (4 - high) / 2) / (4 - high));
}

// The metal most of the block is made of, else the average reflectance of the rest
uint8_t MajorityReflectance(const Block& block) {
    int metals = 0;
    uint8_t metal = 0;
    int bestCount = 0;
    for (const uint8_t* texel : block) {
        if (texel[1] < kFirstMetal) {
            continue;
        }
        metals++;
        int count =
            (int)std::count_if(block.begin(), block.end(), [&](const uint8_t* other) { return other[1] == texel[1]; });
        if (count > bestCount) {
            bestCount = count;
            metal = texel[1];
        }
    }
    return metals >= 2 ? metal : AverageOfMajority(block, 1, kFirstMetal);
}

void DownsampleNormal(const Block& block, uint8_t* out) {
    for (int c = 0; c < 4; c++) {
        out[c] = Average(block, c);
    }
}

void DownsampleSpecular(const Block& block, uint8_t* out) {
    out[0] = Average(block, 0);
    out[1] = MajorityReflectance(block);
    out[2] = AverageOfMajority(block, 2, kFirstSubsurface);
    out[3] = Average(block, 3);
}

template <typename Downsample>
std::vector<uint8_t> HalveLevel(const TextureMipLevel& src, uint32_t width, uint32_t height, Downsample downsample) {
    std::vector<uint8_t> out((size_t)width * height * kTexelBytes);
    for (uint32_t y = 0; y < height; y++) {
        uint32_t y0 = std::min(y * 2, src.height - 1), y1 = std::min(y * 2 + 1, src.height - 1);
        for (uint32_t x = 0; x < width; x++) {
            uint32_t x0 = std::min(x * 2, src.width - 1), x1 = std::min(x * 2 + 1, src.width - 1);
            auto texel = [&](uint32_t tx, uint32_t ty) {
                return src.rgba + ((size_t)ty * src.width + tx) * kTexelBytes;
            };
            downsample({ texel(x0, y0), texel(x1, y0), texel(x0, y1), texel(x1, y1) },
                       &out[((size_t)y * width + x) * kTexelBytes]);
        }
    }
    return out;
}

// Appends every smaller level below the chain's first
template <typename Downsample> void BuildSmallerLevels(MipChain& chain, Downsample downsample) {
    while (chain.levels.back().width > 1 || chain.levels.back().height > 1) {
        const TextureMipLevel& src = chain.levels.back();
        uint32_t width = std::max(src.width / 2, 1u), height = std::max(src.height / 2, 1u);
        chain.storage.push_back(HalveLevel(src, width, height, downsample));
        chain.levels.push_back({ chain.storage.back().data(), width, height });
    }
}

bool IsLoaded(const std::shared_future<std::shared_ptr<Ship::IResource>>& future) {
    return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

std::shared_ptr<Fast::Texture> LoadedMap(const std::shared_future<std::shared_ptr<Ship::IResource>>& future) {
    auto map = std::dynamic_pointer_cast<Fast::Texture>(future.get());
    if (map == nullptr) {
        return nullptr;
    }
    if (map->Type != TextureType::RGBA32bpp || map->ImageData == nullptr ||
        map->ImageDataSize < (uint32_t)map->Width * map->Height * kTexelBytes) {
        SPDLOG_WARN("Material map {} is not raw RGBA, ignoring it", map->GetInitData()->Path);
        return nullptr;
    }
    return map;
}

bool HasHeight(const Fast::Texture* normal) {
    if (normal == nullptr) {
        return false;
    }
    size_t texels = (size_t)normal->Width * normal->Height;
    for (size_t i = 0; i < texels; i++) {
        if (normal->ImageData[i * kTexelBytes + 3] != 255) {
            return true;
        }
    }
    return false;
}

} // namespace

MipChain BuildNormalMapMips(const uint8_t* rgba, uint32_t width, uint32_t height) {
    MipChain chain;
    chain.storage.reserve(16);
    chain.levels.push_back({ rgba, width, height });
    BuildSmallerLevels(chain, DownsampleNormal);
    return chain;
}

MipChain BuildSpecularMapMips(const uint8_t* rgba, uint32_t width, uint32_t height) {
    MipChain chain;
    chain.storage.reserve(16);
    chain.storage.emplace_back(rgba, rgba + (size_t)width * height * kTexelBytes);
    std::vector<uint8_t>& base = chain.storage.back();
    for (size_t i = 3; i < base.size(); i += kTexelBytes) {
        if (base[i] == kNoEmission) {
            base[i] = 0;
        }
    }
    chain.levels.push_back({ base.data(), width, height });
    BuildSmallerLevels(chain, DownsampleSpecular);
    return chain;
}

const MaterialMaps* MaterialMapCache::Find(std::string_view texPath) {
    if (texPath.empty()) {
        return nullptr;
    }
    auto it = mEntries.find(texPath);
    if (it == mEntries.end()) {
        auto resources = Ship::Context::GetRawInstance()->GetResourceManager();
        std::string path(texPath);
        Entry entry;
        entry.normal = resources->LoadResourceAsync(path + "_n", false, BS::pr::low);
        entry.specular = resources->LoadResourceAsync(path + "_s", false, BS::pr::low);
        it = mEntries.emplace(std::move(path), std::move(entry)).first;
    }
    Entry& entry = it->second;
    if (!entry.loaded) {
        if (!IsLoaded(entry.normal) || !IsLoaded(entry.specular)) {
            return nullptr;
        }
        entry.maps.normal = LoadedMap(entry.normal);
        entry.maps.specular = LoadedMap(entry.specular);
        entry.maps.hasHeight = HasHeight(entry.maps.normal.get());
        entry.normal = {};
        entry.specular = {};
        entry.loaded = true;
    }
    return entry.maps.normal != nullptr || entry.maps.specular != nullptr ? &entry.maps : nullptr;
}

void MaterialMapCache::Clear() {
    mEntries.clear();
}

} // namespace Fast
