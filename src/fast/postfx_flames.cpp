#include "fast/postfx_flames.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

// The flame's texture, which its card shows once
constexpr float kTexelsWide = 32.0f;
constexpr float kTexelsHigh = 64.0f;
constexpr float kLongestStep = 0.1f; // Seconds a stall counts for at most
// A flame that lies this far, as a share of its height, from where one was is taken for the same
constexpr float kSameFlame = 0.9f;
constexpr float kSameFlameLeast = 12.0f; // World units, however small it is
constexpr float kVelocityEase = 9.0f;    // Per second
constexpr float kTrailSeconds = 0.11f;   // How far back along its way a flame's tip trails
constexpr float kLongestTrail = 0.75f;   // ...as a share of its height, at most
constexpr float kBreezeLean = 0.1f;
// Seconds its light takes to come and go
constexpr float kLightIn = 0.12f;
constexpr float kLightOut = 0.35f;
// A flame with this many others within its height of it is drawn simpler
constexpr int kCrowd = 3;
constexpr float kDepthSeconds = 0.3f;   // It takes to change
constexpr int kMaxFlameLights = 4;      // At once
constexpr float kShared = 90.0f;        // World units within which flames share a light
constexpr float kLightPerHeight = 5.0f; // World units its light reaches for each of the flame's height
constexpr float kLightStrength = 0.55f; // Of the flame's colors
constexpr float kDimmestReach = 50.0f;
constexpr float kFarthestReach = 250.0f;  // As a torch's
constexpr float kOwnLight = 0.8f;         // How far from a flame its own light may lie, as a share of its height
constexpr float kOwnLightLeast = 25.0f;   // World units, however small it is
constexpr float kSmallestLit = 6.0f;      // Shorter flames than this light nothing
constexpr float kFarthestLight = 3000.0f; // From the eye

float Length(const float v[3]) {
    return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
}

float Distance(const float a[3], const float b[3]) {
    const float d[3] = { a[0] - b[0], a[1] - b[1], a[2] - b[2] };
    return Length(d);
}

float EaseShare(float rate, float step) {
    return 1.0f - std::exp(-rate * step);
}

// Lays the texture's whole card out from one of its triangles. False where the triangle doesn't say how it lies.
bool CardOf(const PostFxFlameCorner tri[3], PostFxFlame& flame) {
    const float a = tri[1].texel[0] - tri[0].texel[0], b = tri[1].texel[1] - tri[0].texel[1];
    const float c = tri[2].texel[0] - tri[0].texel[0], d = tri[2].texel[1] - tri[0].texel[1];
    const float det = a * d - b * c;
    if (std::fabs(det) < 1e-3f) {
        return false;
    }
    for (int i = 0; i < 3; i++) {
        const float e1 = tri[1].world[i] - tri[0].world[i], e2 = tri[2].world[i] - tri[0].world[i];
        const float perS = (e1 * d - e2 * b) / det, perT = (e2 * a - e1 * c) / det;
        flame.right[i] = perS * kTexelsWide * 0.5f;
        flame.up[i] = -perT * kTexelsHigh;
        flame.base[i] =
            tri[0].world[i] + perS * (kTexelsWide * 0.5f - tri[0].texel[0]) + perT * (kTexelsHigh - tri[0].texel[1]);
    }
    return Length(flame.up) > 1e-3f && Length(flame.right) > 1e-3f;
}

bool SameCard(const PostFxFlame& a, const PostFxFlame& b) {
    const float close = Length(a.up) * 1e-3f;
    return Distance(a.base, b.base) < close && Distance(a.up, b.up) < close && Distance(a.right, b.right) < close;
}

// A light that wavers quickly and unevenly, about 1
float Waver(double time, float seed) {
    const float t = (float)std::fmod(time, 3600.0);
    return 1.0f + 0.07f * std::sin(t * 11.3f + seed * 5.0f) + 0.05f * std::sin(t * 17.9f + seed * 9.0f) +
           0.06f * std::sin(t * 5.1f + seed * 3.0f);
}

// Where a flame's light shines from
void MiddleOf(const PostFxFlame& flame, float middle[3]) {
    for (int i = 0; i < 3; i++) {
        middle[i] = flame.base[i] + flame.up[i] * 0.4f;
    }
}

// Whether one of the scene's lights already shines from a flame
bool HasOwnLight(const PostFxParams& params, const PostFxFlame& flame) {
    float middle[3];
    MiddleOf(flame, middle);
    const float reach = std::max(Length(flame.up) * kOwnLight, kOwnLightLeast);
    return std::any_of(params.pointLights, params.pointLights + params.numPointLights,
                       [&](const PostFxPointLight& l) { return l.ofFlame && Distance(l.pos, middle) < reach; });
}

} // namespace

void PostFxFlameCapture::AdvanceClock() {
    const auto now = std::chrono::steady_clock::now();
    mStep = std::clamp(std::chrono::duration<float>(now - mClockAt).count(), 0.0f, kLongestStep);
    mClockAt = now;
    mTime += mStep;
}

// Flames that burn over one another, as on a burning body, hide each other's second sheets
void PostFxFlameCapture::EaseDepths() {
    for (Known& k : mKnown) {
        const float height = Length(k.flame.up);
        // Itself among them
        const auto near = std::count_if(mKnown.begin(), mKnown.end(), [&](const Known& other) {
            return other.seen && Distance(other.flame.base, k.flame.base) < height;
        });
        const float step = mStep / kDepthSeconds;
        k.depth = std::clamp(k.depth + (near > kCrowd ? -step : step), 0.0f, 1.0f);
    }
}

// Flames the last world left out, or that have a light of their own, go dark before they are forgotten
void PostFxFlameCapture::EaseLights(const PostFxParams& params) {
    for (Known& k : mKnown) {
        const bool lights = k.seen && !HasOwnLight(params, k.flame);
        k.lit = std::clamp(k.lit + (lights ? mStep / kLightIn : -mStep / kLightOut), 0.0f, 1.0f);
    }
    mKnown.erase(std::remove_if(mKnown.begin(), mKnown.end(), [](const Known& k) { return !k.seen && k.lit <= 0.0f; }),
                 mKnown.end());
}

void PostFxFlameCapture::FindClusters(const float eye[3]) {
    mClusters.clear();
    for (const Known& k : mKnown) {
        const PostFxFlame& f = k.flame;
        const float height = Length(f.up);
        const float weight = k.lit * f.alpha * height;
        if (height < kSmallestLit || weight <= 0.0f) {
            continue;
        }
        float middle[3];
        MiddleOf(f, middle);
        if (Distance(middle, eye) > kFarthestLight) {
            continue;
        }
        auto near = std::find_if(mClusters.begin(), mClusters.end(), [&](const Cluster& c) {
            const float at[3] = { c.pos[0] / c.weight, c.pos[1] / c.weight, c.pos[2] / c.weight };
            return Distance(at, middle) < kShared;
        });
        if (near == mClusters.end()) {
            near = mClusters.insert(near, Cluster{ .seed = f.seed });
        }
        for (int i = 0; i < 3; i++) {
            near->pos[i] += middle[i] * weight;
            near->color[i] += (f.core[i] * 0.55f + f.edge[i] * 0.45f) * weight;
        }
        near->size = std::max(near->size, height);
        near->lit = std::max(near->lit, k.lit * f.alpha);
        near->weight += weight;
    }
    for (Cluster& c : mClusters) {
        for (int i = 0; i < 3; i++) {
            c.pos[i] /= c.weight;
            c.color[i] /= c.weight;
        }
    }
    std::sort(mClusters.begin(), mClusters.end(),
              [eye](const Cluster& a, const Cluster& b) { return Distance(a.pos, eye) < Distance(b.pos, eye); });
}

void PostFxFlameCapture::BeginWorld(const PostFxParams& params, const float eye[3], bool drawable) {
    AdvanceClock();
    mRun.clear();
    mSeen.clear();
    mOn = drawable && params.flameTexture != nullptr;
    if (!mOn) {
        mKnown.clear();
        mClusters.clear();
        return;
    }
    const PostFxSettings& s = params.settings;
    mTexture = params.flameTexture;
    mLightStrength = std::max(s.flameLight, 0.0f);
    mLightRange = params.flameLightRange;
    for (int i = 0; i < 2; i++) {
        mBreeze[i] = params.openSky ? params.windDir[i] * params.windStrength * kBreezeLean : 0.0f;
    }
    EaseDepths();
    EaseLights(params);
    FindClusters(eye);
    for (Known& k : mKnown) {
        k.seen = false;
    }
}

void PostFxFlameCapture::EndWorld() {
    mOn = false;
}

// The flame nearest to where this one is that this world hasn't drawn yet, or a new one
PostFxFlameCapture::Known& PostFxFlameCapture::Recognize(const PostFxFlame& flame) {
    float nearest = std::max(Length(flame.up) * kSameFlame, kSameFlameLeast);
    Known* found = nullptr;
    for (Known& k : mKnown) {
        const float distance = k.seen ? nearest : Distance(k.flame.base, flame.base);
        if (distance < nearest) {
            nearest = distance;
            found = &k;
        }
    }
    if (found != nullptr) {
        return *found;
    }
    Known born{ .flame = flame };
    born.flame.seed = (float)(std::fmod((double)mBorn++ * 0.618034, 1.0) * 64.0);
    mKnown.push_back(born);
    return mKnown.back();
}

void PostFxFlameCapture::Follow(Known& known, const PostFxFlame& flame) const {
    const float ease = EaseShare(kVelocityEase, mStep);
    for (int i = 0; i < 3; i++) {
        const float moved = mStep > 1e-4f ? (flame.base[i] - known.flame.base[i]) / mStep : known.velocity[i];
        known.velocity[i] += (moved - known.velocity[i]) * ease;
    }
    const float seed = known.flame.seed;
    known.flame = flame;
    known.flame.seed = seed;
    known.seen = true;
}

// How far a flame's tip lies from straight up its card
void PostFxFlameCapture::Lean(const Known& known, PostFxFlame& flame) const {
    const float height = Length(flame.up);
    for (int i = 0; i < 3; i++) {
        flame.lean[i] = -known.velocity[i] * kTrailSeconds;
    }
    const float longest = height * kLongestTrail, trail = Length(flame.lean);
    const float keep = trail > longest ? longest / trail : 1.0f;
    for (float& l : flame.lean) {
        l *= keep;
    }
    flame.lean[0] += mBreeze[0] * height;
    flame.lean[2] += mBreeze[1] * height;
}

void PostFxFlameCapture::Add(const PostFxFlameCorner tri[3], const PostFxFlameTint& tint) {
    PostFxFlame flame{};
    if (!CardOf(tri, flame) || (!mRun.empty() && SameCard(mRun.back(), flame))) {
        return;
    }
    std::copy(tint.core, tint.core + 3, flame.core);
    std::copy(tint.edge, tint.edge + 3, flame.edge);
    flame.alpha = tint.alpha;
    Known& known = Recognize(flame);
    Follow(known, flame);
    flame.seed = known.flame.seed;
    flame.depth = known.depth;
    Lean(known, flame);
    mRun.push_back(flame);
    mSeen.push_back(flame);
}

void PostFxFlameCapture::AddLights(PostFxFrame& frame) const {
    if (mLightStrength <= 0.0f) {
        return;
    }
    int added = 0;
    for (const Cluster& c : mClusters) {
        if (added == kMaxFlameLights || frame.numPointLights == POSTFX_MAX_POINT_LIGHTS) {
            return;
        }
        PostFxPointLight light{};
        for (int i = 0; i < 3; i++) {
            light.pos[i] = light.prevPos[i] = c.pos[i];
            light.color[i] = light.prevColor[i] =
                c.color[i] * kLightStrength * mLightStrength * c.lit * Waver(mTime, c.seed);
        }
        light.radius = light.prevRadius = std::clamp(c.size * kLightPerHeight, kDimmestReach, kFarthestReach);
        light.range = mLightRange;
        light.halo = 0.5f;
        frame.pointLights[frame.numPointLights++] = light;
        added++;
    }
}

} // namespace Fast
