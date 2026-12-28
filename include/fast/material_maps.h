#pragma once

#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "fast/postfx_frame.h"
#include "fast/resource/type/Texture.h"

namespace Fast {

// A texture's mip levels, largest first, and the pixels of the levels built here
struct MipChain {
    std::vector<TextureMipLevel> levels;
    std::vector<std::vector<uint8_t>> storage;
};

struct MaterialMapBuilds;

// A texture's LabPBR companion textures from a texture pack, each null where the pack has none
struct MaterialMaps {
    std::shared_ptr<Fast::Texture> normal;   // "_n"
    std::shared_ptr<Fast::Texture> specular; // "_s"
    NormalMapHeights heights;
    std::shared_ptr<MaterialMapBuilds> builds;
};

// Averages each 2x2 block, which suits a normal map's tilt, AO and height. Heights reaching `heightRange` of the full
// depth are first spread over all of it, so parallax marches only through the depths the map uses.
MipChain BuildNormalMapMips(const uint8_t* rgba, uint32_t width, uint32_t height, float heightRange);

// A LabPBR material map's green and blue hold codes rather than amounts: named metals from 230 up in green, and
// porosity up to 64 against subsurface scattering above it in blue. Averaging across those would invent materials, so
// smaller levels keep whichever kind fills most of each block. Emission's 255 ("none") becomes 0 so it averages too.
MipChain BuildSpecularMapMips(const uint8_t* rgba, uint32_t width, uint32_t height);

// How much a growth map grows a kind of plant at texture coordinates (u, v), both of the nearest texel's plants
// together, wrapping as its texture does (wrap holds the N64's cms and cmt), as the plants' shaders read it
float GrowthAmountAt(const Texture& growth, float u, float v, const uint8_t wrap[2], uint8_t kind);

class MipBuilder;

// Finds texture packs' LabPBR maps, which sit next to the texture they belong to at the same path plus "_n" or "_s".
// They load and have their mip chains built in the background, and the texture draws without them until they are
// ready.
class MaterialMapCache {
  public:
    MaterialMapCache();
    ~MaterialMapCache();

    // The maps of the texture at texPath, or null while they load and when it has none
    const MaterialMaps* Find(std::string_view texPath);
    // Invalidates every pointer Find returned
    void Clear();
    // One of the maps' mip chains to upload, handed over once. Asked for again, it is built again in the background,
    // and empty until then.
    std::optional<MipChain> TakeMips(const MaterialMaps& maps, bool specular);
    // The texture's growth map ("_g", where plants grow on it), or null while it loads and when it has none. Its own
    // lookup, so grass can read growth maps without loading LabPBR maps that aren't drawn.
    const Fast::Texture* FindGrowthMap(std::string_view texPath);
    // The placed plants (kPostFxWallMoss, ...) a growth map FindGrowthMap returned grows anywhere
    uint8_t PlacedPlants(const Fast::Texture* map) const {
        auto it = mPlacedPlants.find(map);
        return it != mPlacedPlants.end() ? it->second : 0;
    }

    // Where a growth map FindGrowthMap returned paints ice crystals, null where it paints none
    const PaintedCells* IceCells(const Fast::Texture* map) const {
        auto it = mIceCells.find(map);
        return it != mIceCells.end() ? &it->second : nullptr;
    }

  private:
    using Future = std::shared_future<std::shared_ptr<Ship::IResource>>;

    struct Entry {
        Future normal;
        Future specular;
        MaterialMaps maps;
        bool loaded = false; // The maps themselves
        bool ready = false;  // And their first mip chains
    };

    bool Load(Entry& entry);
    bool FinishFirstBuilds(Entry& entry);
    void StartBuild(const MaterialMaps& maps, bool specular);

    struct PathHash {
        using is_transparent = void;
        size_t operator()(std::string_view path) const {
            return std::hash<std::string_view>()(path);
        }
    };

    std::unordered_map<std::string, Entry, PathHash, std::equal_to<>> mEntries;
    struct GrowthEntry {
        Future loading;
        std::shared_ptr<Fast::Texture> map;
    };
    std::unordered_map<std::string, GrowthEntry, PathHash, std::equal_to<>> mGrowthMaps;
    std::unordered_map<const Fast::Texture*, uint8_t> mPlacedPlants;
    std::unordered_map<const Fast::Texture*, PaintedCells> mIceCells;
    std::unique_ptr<MipBuilder> mBuilder;
};

} // namespace Fast
