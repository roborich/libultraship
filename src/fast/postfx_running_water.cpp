#include "fast/postfx_running_water.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace Fast {

namespace {

constexpr int kSize = PostFxRunningWater::kSize;
constexpr float kTau = 6.2831853f;

struct Field {
    std::vector<float> texels = std::vector<float>((size_t)kSize * kSize);
    float& At(int x, int y) {
        return texels[(size_t)y * kSize + x];
    }
    float Wrapped(int x, int y) const {
        return texels[(size_t)(y & (kSize - 1)) * kSize + (x & (kSize - 1))];
    }
};

// 0 to 1, the same on every platform
float Hash(int x, int y, uint32_t seed) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return (float)(h >> 8) / 16777216.0f;
}

int Wrap(int i, int period) {
    return ((i % period) + period) % period;
}

// Smooth noise from 0 to 1 that repeats after `period` cells
float Noise(float x, float y, int period, uint32_t seed) {
    const int cx = (int)std::floor(x), cy = (int)std::floor(y);
    auto smooth = [](float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); };
    const float fx = smooth(x - cx), fy = smooth(y - cy);
    auto corner = [&](int dx, int dy) { return Hash(Wrap(cx + dx, period), Wrap(cy + dy, period), seed); };
    const float low = corner(0, 0) + (corner(1, 0) - corner(0, 0)) * fx;
    const float high = corner(0, 1) + (corner(1, 1) - corner(0, 1)) * fx;
    return low + (high - low) * fy;
}

// How near a point is to a net of threads around scattered holes, one hole a cell: 1 on a thread, 0 well inside a hole
float Net(float x, float y, int period, uint32_t seed) {
    const int cx = (int)std::floor(x), cy = (int)std::floor(y);
    float nearest = 9.0f, second = 9.0f;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            const int hx = Wrap(cx + dx, period), hy = Wrap(cy + dy, period);
            const float px = cx + dx + 0.1f + 0.8f * Hash(hx, hy, seed),
                        py = cy + dy + 0.1f + 0.8f * Hash(hx, hy, seed + 1);
            const float d = std::hypot(px - x, py - y);
            second = std::min(second, std::max(nearest, d));
            nearest = std::min(nearest, d);
        }
    }
    return 1.0f - std::clamp((second - nearest) * 1.6f, 0.0f, 1.0f);
}

// The foam: large holes with small ones in the foam between them, bent so none are regular, and thicker in some places
// than in others
float Foam(float u, float v) {
    const float bendX = Noise(u * 5, v * 5, 5, 11) - 0.5f + (Noise(u * 13, v * 13, 13, 12) - 0.5f) * 0.4f;
    const float bendY = Noise(u * 5, v * 5, 5, 13) - 0.5f + (Noise(u * 13, v * 13, 13, 14) - 0.5f) * 0.4f;
    const float x = u + bendX * 0.13f, y = v + bendY * 0.13f;
    const float patches = Noise(x * 4, y * 4, 4, 21) * 0.6f + Noise(x * 9, y * 9, 9, 22) * 0.4f;
    const float grain = Noise(u * 64, v * 64, 64, 23) * 0.6f + Noise(u * 128, v * 128, 128, 24) * 0.4f;
    return Net(x * 7, y * 7, 7, 31) * 0.34f + Net(x * 17, y * 17, 17, 33) * 0.24f + patches * 0.75f + grain * 0.16f;
}

// Replaces each texel by the share of all texels below it
void Rank(Field& field) {
    std::vector<uint32_t> order(field.texels.size());
    std::iota(order.begin(), order.end(), 0u);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return field.texels[a] < field.texels[b]; });
    for (size_t i = 0; i < order.size(); i++) {
        field.texels[order[i]] = (float)i / (float)(order.size() - 1);
    }
}

// Gentle ripples: waves of many lengths, each running a way of its own and crossing the tile a whole number of times
// each way
Field Ripples() {
    constexpr int kWaves = 56;
    constexpr float kShortest = 26.0f; // Waves across the tile, from about 3 for the longest
    Field field;
    for (int i = 0; i < kWaves; i++) {
        const float across = 3.0f * std::pow(kShortest / 3.0f, (i + Hash(i, 0, 51)) / kWaves);
        const float way = Hash(i, 1, 51) * kTau;
        const float kx = std::round(std::cos(way) * across), ky = std::round(std::sin(way) * across);
        const float phase = Hash(i, 2, 51) * kTau, height = 1.0f / std::pow(std::max(std::hypot(kx, ky), 1.0f), 1.2f);
        // sin(a + b) = sin a cos b + cos a sin b, so the waves need only a row and a column of sines each
        std::vector<float> sinX(kSize), cosX(kSize);
        for (int x = 0; x < kSize; x++) {
            sinX[x] = std::sin(kTau * kx * x / kSize + phase) * height;
            cosX[x] = std::cos(kTau * kx * x / kSize + phase) * height;
        }
        for (int y = 0; y < kSize; y++) {
            const float sinY = std::sin(kTau * ky * y / kSize), cosY = std::cos(kTau * ky * y / kSize);
            for (int x = 0; x < kSize; x++) {
                field.At(x, y) += sinX[x] * cosY + cosX[x] * sinY;
            }
        }
    }
    return field;
}

template <typename Value> Field Fill(Value value) {
    Field field;
    for (int y = 0; y < kSize; y++) {
        for (int x = 0; x < kSize; x++) {
            field.At(x, y) = value((x + 0.5f) / kSize, (y + 0.5f) / kSize);
        }
    }
    return field;
}

uint8_t ToByte(float v) {
    return (uint8_t)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f);
}

} // namespace

PostFxRunningWater BuildPostFxRunningWater() {
    Field foam = Fill(Foam);
    Rank(foam);
    const Field ripples = Ripples();
    constexpr float kSlope = 5.0f; // Brings the slopes into a byte's range
    constexpr float kHeight = 0.2f;
    PostFxRunningWater out;
    out.texels.resize((size_t)kSize * kSize * 4);
    for (int y = 0; y < kSize; y++) {
        for (int x = 0; x < kSize; x++) {
            const float dx = (ripples.Wrapped(x + 1, y) - ripples.Wrapped(x - 1, y)) * 0.5f;
            const float dy = (ripples.Wrapped(x, y + 1) - ripples.Wrapped(x, y - 1)) * 0.5f;
            uint8_t* texel = &out.texels[((size_t)y * kSize + x) * 4];
            texel[0] = ToByte(foam.At(x, y));
            texel[1] = ToByte(128.0f / 255.0f + dx * kSlope);
            texel[2] = ToByte(128.0f / 255.0f + dy * kSlope);
            texel[3] = ToByte(0.5f + ripples.Wrapped(x, y) * kHeight);
        }
    }
    return out;
}

} // namespace Fast
