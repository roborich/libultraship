#include "fast/material_maps.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <numeric>
#include <thread>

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

template <typename Future> bool IsReady(const Future& future) {
    return future.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
}

std::shared_ptr<Fast::Texture> LoadedMap(const std::shared_future<std::shared_ptr<Ship::IResource>>& future) {
    auto map = std::dynamic_pointer_cast<Fast::Texture>(future.get());
    if (map == nullptr) {
        return nullptr;
    }
    if (map->Type != TextureType::RGBA32bpp || map->ImageData == nullptr || map->Width == 0 || map->Height == 0 ||
        map->ImageDataSize < (uint32_t)map->Width * map->Height * kTexelBytes) {
        SPDLOG_WARN("Material map {} is not raw RGBA, ignoring it", map->GetInitData()->Path);
        return nullptr;
    }
    return map;
}

// Which of the placed plants a kind is
uint8_t PlacedPlantOfKind(uint8_t kind) {
    if (kind >= kPostFxFirstFlowerKind && kind < kPostFxFirstFlowerKind + kPostFxMaxFlowers) {
        return kPostFxFlowers;
    }
    switch (kind) {
        case kPostFxMossKind:
            return kPostFxWallMoss;
        case kPostFxVineKind:
            return kPostFxWallVines;
        case kPostFxLawnKind:
        case kPostFxTownGrassKind:
            return kPostFxWallGrass;
        case kPostFxIceKind:
            return kPostFxIceCrystals;
        default:
            return 0;
    }
}

// A texture coordinate wrapped as the N64's cm bits say: clamped (G_TX_CLAMP), mirrored (G_TX_MIRROR), or repeating
float WrapCoord(float t, uint8_t cm) {
    constexpr uint8_t kMirror = 0x1, kClamp = 0x2;
    if ((cm & kMirror) != 0) {
        t = std::abs(t);
        const float period = t - 2.0f * std::floor(t * 0.5f);
        t = period > 1.0f ? 2.0f - period : period;
    }
    return (cm & kClamp) != 0 ? std::clamp(t, 0.0f, 1.0f) : t - std::floor(t);
}

// The placed plants a growth map grows anywhere. Each texel holds two plants: an amount and a kind in red
// and green, and again in blue and alpha.
uint8_t PlacedPlantsIn(const Fast::Texture& growth) {
    uint8_t plants = 0;
    size_t texels = (size_t)growth.Width * growth.Height;
    for (size_t i = 0; i < texels; i++) {
        const uint8_t* texel = growth.ImageData + i * kTexelBytes;
        plants |= (texel[0] > 0 ? PlacedPlantOfKind(texel[1]) : 0) | (texel[2] > 0 ? PlacedPlantOfKind(texel[3]) : 0);
    }
    return plants;
}

// The kind's share of the grid's cells: every one a texel that paints it touches
PaintedCells PaintedCellsOf(const Fast::Texture& growth, uint8_t kind) {
    constexpr uint32_t kCells = PaintedCells::kCells;
    PaintedCells cells;
    const uint32_t w = growth.Width, h = growth.Height;
    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            const uint8_t* texel = growth.ImageData + ((size_t)y * w + x) * kTexelBytes;
            if (!((texel[0] > 0 && texel[1] == kind) || (texel[2] > 0 && texel[3] == kind))) {
                continue;
            }
            for (uint32_t row = y * kCells / h; row <= ((y + 1) * kCells - 1) / h; row++) {
                for (uint32_t column = x * kCells / w; column <= ((x + 1) * kCells - 1) / w; column++) {
                    cells.rows[row] |= 1u << column;
                }
            }
        }
    }
    return cells;
}

// The cells along an axis that texture coordinates from one to another fall in, as bits
uint32_t CellsAcross(float from, float to, uint8_t wrap) {
    constexpr int kCells = PaintedCells::kCells;
    if (!(to - from < 2.0f)) {
        return ~0u; // All of it, even mirrored
    }
    uint32_t cells = 0;
    for (int i = (int)std::floor(from * kCells); i <= (int)std::floor(to * kCells); i++) {
        cells |= 1u << std::min((int)(WrapCoord((i + 0.5f) / kCells, wrap) * kCells), kCells - 1);
    }
    return cells;
}

// How deep a normal map's heights reach, as a share of LabPBR's full depth: 0 when its alpha is all 255
float HeightRange(const Fast::Texture& normal) {
    size_t texels = (size_t)normal.Width * normal.Height;
    uint8_t lowest = 255;
    for (size_t i = 0; i < texels; i++) {
        lowest = std::min(lowest, normal.ImageData[i * kTexelBytes + 3]);
    }
    return (255 - lowest) / 255.0f;
}

// The height, as a share of the depth the map reaches, that its lowest kGapShare of texels lie under: where rain
// gathers first. Gaps are what the rest of the surface stands above, so a map whose deepest height alone covers more
// than that has none, and its line is at the bottom.
float GapLine(const Fast::Texture& normal, float range) {
    constexpr float kGapShare = 0.15f;
    if (range <= 0.0f) {
        return 0.0f;
    }
    size_t texels = (size_t)normal.Width * normal.Height;
    std::array<size_t, 256> counts{};
    for (size_t i = 0; i < texels; i++) {
        counts[normal.ImageData[i * kTexelBytes + 3]]++;
    }
    size_t below = 0;
    for (int alpha = 0; alpha < 256; alpha++) {
        if (below + counts[alpha] > texels * kGapShare) {
            return std::clamp(1.0f - (255 - alpha) / (255.0f * range), 0.0f, 1.0f);
        }
        below += counts[alpha];
    }
    return 1.0f;
}

// Averages each value with those within `radius` of it along each row, wrapping as a tiling texture does
void BlurRows(const std::vector<float>& in, std::vector<float>& out, int width, int height, int radius) {
    const float weight = 1.0f / (float)(2 * radius + 1);
    std::vector<float> line((size_t)width + 2 * radius + 1);
    for (int y = 0; y < height; y++) {
        const float* row = &in[(size_t)y * width];
        std::copy(row + width - radius, row + width, line.begin());
        std::copy(row, row + width, line.begin() + radius);
        std::copy(row, row + radius + 1, line.begin() + radius + width);
        float sum = std::accumulate(line.begin(), line.begin() + 2 * radius + 1, 0.0f);
        for (int x = 0; x < width; x++) {
            out[(size_t)y * width + x] = sum * weight;
            sum += line[(size_t)x + 2 * radius + 1] - line[x];
        }
    }
}

// ...and along each column, a row at a time
void BlurColumns(const std::vector<float>& in, std::vector<float>& out, int width, int height, int radius) {
    const float weight = 1.0f / (float)(2 * radius + 1);
    auto row = [&](int y) { return &in[(size_t)((y + height) % height) * width]; };
    std::vector<float> sums(width);
    for (int y = -radius; y <= radius; y++) {
        std::transform(sums.begin(), sums.end(), row(y), sums.begin(), std::plus<float>());
    }
    for (int y = 0; y < height; y++) {
        const float *enters = row(y + radius + 1), *leaves = row(y - radius);
        for (int x = 0; x < width; x++) {
            out[(size_t)y * width + x] = sums[x] * weight;
            sums[x] += enters[x] - leaves[x];
        }
    }
}

// Heights on a few 8-bit levels are terraces, which stretching would turn into cliffs. Smoothed over ever smaller
// distances, never by more than the half level rounding them to 8 bits took, they slope from each level to the next.
std::vector<float> SmoothHeights(const uint8_t* rgba, int width, int height) {
    std::vector<float> levels((size_t)width * height);
    for (size_t i = 0; i < levels.size(); i++) {
        levels[i] = rgba[i * kTexelBytes + 3];
    }
    std::vector<float> heights = levels, rows(levels.size());
    for (int radius = std::min(width, height) / 8; radius > 0; radius /= 2) {
        BlurRows(heights, rows, width, height, radius);
        BlurColumns(rows, heights, width, height, radius);
        for (size_t i = 0; i < levels.size(); i++) {
            heights[i] = std::clamp(heights[i], levels[i] - 0.5f, std::min(levels[i] + 0.5f, 255.0f));
        }
    }
    return heights;
}

// Spreads heights that reach `range` of the full depth over the whole of it
void StretchHeights(std::vector<uint8_t>& rgba, uint32_t width, uint32_t height, float range) {
    // With more levels than this, the steps between them are small in what the map stretches to
    constexpr float kFewLevels = 16.0f / 255.0f;
    std::vector<float> smooth;
    if (range <= kFewLevels) {
        smooth = SmoothHeights(rgba.data(), (int)width, (int)height);
    }
    for (size_t i = 3; i < rgba.size(); i += kTexelBytes) {
        const float value = smooth.empty() ? rgba[i] : smooth[i / kTexelBytes];
        const int depth = (int)std::lround((255.0f - value) / range);
        rgba[i] = (uint8_t)(255 - std::min(depth, 255));
    }
}

} // namespace

bool PaintedCells::AnyIn(const float from[2], const float to[2], const uint8_t wrap[2]) const {
    const uint32_t across = CellsAcross(from[0], to[0], wrap[0]);
    const uint32_t down = CellsAcross(from[1], to[1], wrap[1]);
    for (int row = 0; row < kCells; row++) {
        if ((down >> row & 1) != 0 && (rows[row] & across) != 0) {
            return true;
        }
    }
    return false;
}

float GrowthAmountAt(const Texture& growth, float u, float v, const uint8_t wrap[2], uint8_t kind) {
    const uint32_t x = std::min((uint32_t)(WrapCoord(u, wrap[0]) * growth.Width), (uint32_t)growth.Width - 1);
    const uint32_t y = std::min((uint32_t)(WrapCoord(v, wrap[1]) * growth.Height), (uint32_t)growth.Height - 1);
    const uint8_t* texel = growth.ImageData + ((size_t)y * growth.Width + x) * kTexelBytes;
    const float first = texel[1] == kind ? texel[0] / 255.0f : 0.0f;
    const float second = texel[3] == kind ? texel[2] / 255.0f : 0.0f;
    return 1.0f - (1.0f - first) * (1.0f - second);
}

// A map's mip chain, built off the render thread
struct BuiltMap {
    MipChain mips;
    NormalMapHeights heights;
};

// The mip chains of a texture's maps, [0] normal and [1] specular: being built, or built and not yet uploaded
struct MaterialMapBuilds {
    struct Slot {
        std::future<BuiltMap> building;
        std::optional<MipChain> built;
    };
    Slot slots[2];
};

// One thread that builds mip chains in the order they are asked for. Chains still waiting when it stops are dropped.
class MipBuilder {
  public:
    MipBuilder() : mThread([this] { Run(); }) {
    }

    ~MipBuilder() {
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mStop = true;
        }
        mWake.notify_one();
        mThread.join();
    }

    std::future<BuiltMap> Build(std::shared_ptr<Fast::Texture> map, bool specular) {
        std::packaged_task<BuiltMap()> task([map, specular] {
            BuiltMap built;
            if (specular) {
                built.mips = BuildSpecularMapMips(map->ImageData, map->Width, map->Height);
            } else {
                built.heights.range = HeightRange(*map);
                built.heights.gapLine = GapLine(*map, built.heights.range);
                built.mips = BuildNormalMapMips(map->ImageData, map->Width, map->Height, built.heights.range);
            }
            return built;
        });
        std::future<BuiltMap> future = task.get_future();
        {
            std::lock_guard<std::mutex> lock(mMutex);
            mQueue.push_back(std::move(task));
        }
        mWake.notify_one();
        return future;
    }

  private:
    void Run() {
        for (;;) {
            std::packaged_task<BuiltMap()> task;
            {
                std::unique_lock<std::mutex> lock(mMutex);
                mWake.wait(lock, [this] { return mStop || !mQueue.empty(); });
                if (mStop) {
                    return;
                }
                task = std::move(mQueue.front());
                mQueue.pop_front();
            }
            task();
        }
    }

    std::mutex mMutex;
    std::condition_variable mWake;
    std::deque<std::packaged_task<BuiltMap()>> mQueue;
    bool mStop = false;
    std::thread mThread; // Last, so it starts once the rest is ready
};

MipChain BuildNormalMapMips(const uint8_t* rgba, uint32_t width, uint32_t height, float heightRange) {
    MipChain chain;
    chain.storage.reserve(16);
    if (heightRange > 0.0f && heightRange < 1.0f) {
        chain.storage.emplace_back(rgba, rgba + (size_t)width * height * kTexelBytes);
        StretchHeights(chain.storage.back(), width, height, heightRange);
        rgba = chain.storage.back().data();
    }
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

MaterialMapCache::MaterialMapCache() = default;
MaterialMapCache::~MaterialMapCache() = default;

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
    if (!entry.ready && !(Load(entry) && FinishFirstBuilds(entry))) {
        return nullptr;
    }
    return entry.maps.normal != nullptr || entry.maps.specular != nullptr ? &entry.maps : nullptr;
}

// Takes the maps once both have loaded, and starts building their mip chains
bool MaterialMapCache::Load(Entry& entry) {
    if (entry.loaded) {
        return true;
    }
    if (!IsReady(entry.normal) || !IsReady(entry.specular)) {
        return false;
    }
    entry.maps.normal = LoadedMap(entry.normal);
    entry.maps.specular = LoadedMap(entry.specular);
    entry.normal = {};
    entry.specular = {};
    entry.maps.builds = std::make_shared<MaterialMapBuilds>();
    for (bool specular : { false, true }) {
        StartBuild(entry.maps, specular);
    }
    entry.loaded = true;
    return true;
}

// The first chains also tell whether the normal map holds heights
bool MaterialMapCache::FinishFirstBuilds(Entry& entry) {
    MaterialMapBuilds& builds = *entry.maps.builds;
    for (const MaterialMapBuilds::Slot& slot : builds.slots) {
        if (slot.building.valid() && !IsReady(slot.building)) {
            return false;
        }
    }
    for (int i = 0; i < 2; i++) {
        MaterialMapBuilds::Slot& slot = builds.slots[i];
        if (slot.building.valid()) {
            BuiltMap built = slot.building.get();
            slot.built = std::move(built.mips);
            if (i == 0) {
                entry.maps.heights = built.heights;
            }
        }
    }
    entry.ready = true;
    return true;
}

void MaterialMapCache::StartBuild(const MaterialMaps& maps, bool specular) {
    const std::shared_ptr<Fast::Texture>& map = specular ? maps.specular : maps.normal;
    if (map == nullptr) {
        return;
    }
    if (mBuilder == nullptr) {
        mBuilder = std::make_unique<MipBuilder>();
    }
    maps.builds->slots[specular ? 1 : 0].building = mBuilder->Build(map, specular);
}

std::optional<MipChain> MaterialMapCache::TakeMips(const MaterialMaps& maps, bool specular) {
    if (maps.builds == nullptr) {
        return std::nullopt;
    }
    MaterialMapBuilds::Slot& slot = maps.builds->slots[specular ? 1 : 0];
    if (slot.building.valid() && IsReady(slot.building)) {
        slot.built = slot.building.get().mips;
    }
    if (slot.built.has_value()) {
        std::optional<MipChain> mips = std::move(slot.built);
        slot.built.reset();
        return mips;
    }
    if (!slot.building.valid()) {
        StartBuild(maps, specular);
    }
    return std::nullopt;
}

const Fast::Texture* MaterialMapCache::FindGrowthMap(std::string_view texPath) {
    if (texPath.empty()) {
        return nullptr;
    }
    auto it = mGrowthMaps.find(texPath);
    if (it == mGrowthMaps.end()) {
        auto resources = Ship::Context::GetRawInstance()->GetResourceManager();
        std::string path(texPath);
        GrowthEntry entry;
        entry.loading = resources->LoadResourceAsync(path + "_g", false, BS::pr::low);
        it = mGrowthMaps.emplace(std::move(path), std::move(entry)).first;
    }
    GrowthEntry& entry = it->second;
    if (entry.loading.valid()) {
        if (!IsReady(entry.loading)) {
            return nullptr;
        }
        entry.map = LoadedMap(entry.loading);
        entry.loading = {};
        const uint8_t plants = entry.map != nullptr ? PlacedPlantsIn(*entry.map) : 0;
        if (plants != 0) {
            mPlacedPlants[entry.map.get()] = plants;
        }
        if ((plants & kPostFxIceCrystals) != 0) {
            mIceCells[entry.map.get()] = PaintedCellsOf(*entry.map, kPostFxIceKind);
        }
    }
    return entry.map.get();
}

void MaterialMapCache::Clear() {
    mEntries.clear();
    mGrowthMaps.clear();
    mPlacedPlants.clear();
    mIceCells.clear();
}

} // namespace Fast
