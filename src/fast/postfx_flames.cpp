#include "fast/postfx_flames.h"

#include <algorithm>
#include <cmath>
#include <iterator>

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
constexpr float kDepthSeconds = 0.3f; // It takes to change
constexpr int kMaxFlameLights = 6;    // At once
constexpr float kKeptUnseen = 0.35f;  // Seconds a flame is remembered for once it isn't drawn
constexpr float kGlowEase = 15.0f;    // Per second, as its light moves
constexpr float kPartSpan = 130.0f;   // World units across of a fire that share one point of light
constexpr size_t kMaxParts = 4;
// A wide fire's points each light what is near them more and reach less far, or together they would light everything
// from all sides alike and leave no shadows
constexpr float kPartReach = 0.7f;
constexpr float kPartBrighter = 1.7f;
constexpr float kBodyClearance = 0.6f;  // Of the height its flames spread over
constexpr float kShared = 90.0f;        // World units within which flames share a light
constexpr float kLightPerHeight = 5.0f; // World units its light reaches for each of the flame's height
constexpr float kLightStrength = 0.55f; // Of the flame's colors
constexpr float kTorchTall = 50.0f;     // World units. Taller flames shine brighter...
constexpr float kBrightest = 1.5f;      // ...up to this many times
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

// Tall flames shine brighter than small ones, as their reach alone doesn't show past a torch's
float TallShare(float height) {
    return std::clamp(height / kTorchTall, 1.0f, kBrightest);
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

// A flame and the point its light shines from
struct Ember {
    const PostFxFlame* flame;
    float pos[3];
};
using Fire = std::vector<Ember>;

// Flames that burn within reach of one another, one after the next, are one fire
std::vector<Fire> SplitIntoFires(std::vector<Ember> left) {
    std::vector<Fire> fires;
    while (!left.empty()) {
        Fire fire = { left.front() };
        left.erase(left.begin());
        for (size_t i = 0; i < fire.size(); i++) {
            const Ember from = fire[i];
            const auto joins = [&](const Ember& e) { return Distance(e.pos, from.pos) < kShared; };
            std::copy_if(left.begin(), left.end(), std::back_inserter(fire), joins);
            left.erase(std::remove_if(left.begin(), left.end(), joins), left.end());
        }
        fires.push_back(std::move(fire));
    }
    return fires;
}

struct Spot {
    float pos[3];
};

Spot SpotOf(const Ember& e) {
    return { { e.pos[0], e.pos[1], e.pos[2] } };
}

size_t NearestSpot(const std::vector<Spot>& spots, const Ember& e) {
    return std::min_element(
               spots.begin(), spots.end(),
               [&](const Spot& a, const Spot& b) { return Distance(a.pos, e.pos) < Distance(b.pos, e.pos); }) -
           spots.begin();
}

const Ember& FarthestFrom(const Fire& fire, const std::vector<Spot>& spots) {
    const auto away = [&](const Ember& e) { return Distance(spots[NearestSpot(spots, e)].pos, e.pos); };
    return *std::max_element(fire.begin(), fire.end(),
                             [&](const Ember& a, const Ember& b) { return away(a) < away(b); });
}

// A wide fire, such as a ring, shines from a few points spread evenly over it: each as far from the others as can be
std::vector<Fire> SplitIntoParts(const Fire& fire) {
    std::vector<Spot> spots = { SpotOf(FarthestFrom(fire, { SpotOf(fire[0]) })) };
    const float* far = FarthestFrom(fire, spots).pos;
    const float across = std::hypot(far[0] - spots[0].pos[0], far[2] - spots[0].pos[2]);
    const size_t count = std::min({ (size_t)(across / kPartSpan) + 1, kMaxParts, fire.size() });
    while (spots.size() < count) {
        spots.push_back(SpotOf(FarthestFrom(fire, spots)));
    }
    std::vector<Fire> parts(spots.size());
    for (const Ember& e : fire) {
        parts[NearestSpot(spots, e)].push_back(e);
    }
    parts.erase(std::remove_if(parts.begin(), parts.end(), [](const Fire& p) { return p.empty(); }), parts.end());
    return parts;
}

// Flames over one another burn on a body. The light in its middle has to clear it, or it would darken all around it.
float ShadowNearOf(const Fire& fire) {
    const auto [low, high] = std::minmax_element(
        fire.begin(), fire.end(), [](const Ember& a, const Ember& b) { return a.flame->base[1] < b.flame->base[1]; });
    return std::max((high->flame->base[1] - low->flame->base[1]) * kBodyClearance, POSTFX_MAX_POINT_SHADOW_NEAR);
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

// Kept a little longer than they are drawn, as some flames blink
void PostFxFlameCapture::ForgetUnseen() {
    for (Known& k : mKnown) {
        k.unseen = k.seen ? 0.0f : k.unseen + mStep;
    }
    mKnown.erase(std::remove_if(mKnown.begin(), mKnown.end(), [](const Known& k) { return k.unseen > kKeptUnseen; }),
                 mKnown.end());
}

void PostFxFlameCapture::SortNearestFirst(std::vector<Glow>& glows, const float eye[3]) {
    std::sort(glows.begin(), glows.end(),
              [eye](const Glow& a, const Glow& b) { return Distance(a.pos, eye) < Distance(b.pos, eye); });
}

// The points the fires that have no light of their own shine from, nearest first
std::vector<PostFxFlameCapture::Glow> PostFxFlameCapture::FindGlows(const PostFxParams& params,
                                                                    const float eye[3]) const {
    std::vector<Ember> burning;
    for (const Known& k : mKnown) {
        Ember e{ .flame = &k.flame };
        MiddleOf(k.flame, e.pos);
        if (k.seen && Length(k.flame.up) >= kSmallestLit && k.flame.alpha > 0.0f &&
            Distance(e.pos, eye) < kFarthestLight && !HasOwnLight(params, k.flame)) {
            burning.push_back(e);
        }
    }
    std::vector<Glow> glows;
    for (const Fire& fire : SplitIntoFires(burning)) {
        const float shadowNear = ShadowNearOf(fire);
        const std::vector<Fire> parts = SplitIntoParts(fire);
        for (const Fire& part : parts) {
            Glow glow{ .seed = part[0].flame->seed,
                       .spread = parts.size() > 1 ? 1.0f : 0.0f,
                       .shadowNear = shadowNear };
            float total = 0.0f;
            for (const Ember& e : part) {
                const PostFxFlame& f = *e.flame;
                const float height = Length(f.up), weight = f.alpha * height;
                for (int i = 0; i < 3; i++) {
                    glow.pos[i] += e.pos[i] * weight;
                    glow.color[i] += (f.core[i] * 0.55f + f.edge[i] * 0.45f) * weight;
                }
                glow.size = std::max(glow.size, height);
                glow.lit = std::max(glow.lit, f.alpha);
                total += weight;
            }
            for (int i = 0; i < 3; i++) {
                glow.pos[i] /= total;
                glow.color[i] /= total;
            }
            glows.push_back(glow);
        }
    }
    SortNearestFirst(glows, eye);
    glows.resize(std::min(glows.size(), (size_t)kMaxFlameLights));
    return glows;
}

// Moves the lights toward what was found, each to the nearest, so that none jumps as fires part and join
void PostFxFlameCapture::FollowGlows(const std::vector<Glow>& found) {
    std::vector<bool> taken(mGlows.size(), false);
    std::vector<Glow> born;
    const float ease = EaseShare(kGlowEase, mStep);
    for (const Glow& to : found) {
        float nearest = std::max(kShared, to.size);
        int known = -1;
        for (size_t i = 0; i < mGlows.size(); i++) {
            const float distance = Distance(mGlows[i].pos, to.pos);
            if (!taken[i] && distance < nearest) {
                nearest = distance;
                known = (int)i;
            }
        }
        if (known < 0) {
            born.push_back(to);
            born.back().lit = std::min(mStep / kLightIn, to.lit);
            continue;
        }
        taken[known] = true;
        Glow& glow = mGlows[known];
        for (int i = 0; i < 3; i++) {
            glow.pos[i] += (to.pos[i] - glow.pos[i]) * ease;
            glow.color[i] += (to.color[i] - glow.color[i]) * ease;
        }
        glow.size += (to.size - glow.size) * ease;
        glow.spread += (to.spread - glow.spread) * ease;
        glow.shadowNear += (to.shadowNear - glow.shadowNear) * ease;
        glow.lit = std::clamp(to.lit, glow.lit - mStep / kLightOut, glow.lit + mStep / kLightIn);
    }
    for (size_t i = 0; i < taken.size(); i++) {
        mGlows[i].lit -= taken[i] ? 0.0f : mStep / kLightOut;
    }
    mGlows.erase(std::remove_if(mGlows.begin(), mGlows.end(), [](const Glow& g) { return g.lit <= 0.0f; }),
                 mGlows.end());
    mGlows.insert(mGlows.end(), born.begin(), born.end());
}

void PostFxFlameCapture::BeginWorld(const PostFxParams& params, const float eye[3], bool drawable) {
    AdvanceClock();
    mRun.clear();
    mSeen.clear();
    mOn = drawable && params.flameTexture != nullptr;
    if (!mOn) {
        mKnown.clear();
        mGlows.clear();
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
    ForgetUnseen();
    FollowGlows(FindGlows(params, eye));
    SortNearestFirst(mGlows, eye); // The last of them go without where the frame has no room for all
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

void PostFxFlameCapture::AddLights(PostFxPointLight lights[POSTFX_MAX_POINT_LIGHTS], int& count) const {
    if (mLightStrength <= 0.0f) {
        return;
    }
    for (const Glow& glow : mGlows) {
        if (count == POSTFX_MAX_POINT_LIGHTS) {
            return;
        }
        PostFxPointLight light{};
        const float strength = kLightStrength * TallShare(glow.size) * mLightStrength * glow.lit *
                               std::lerp(1.0f, kPartBrighter, glow.spread) * Waver(mTime, glow.seed);
        for (int i = 0; i < 3; i++) {
            light.pos[i] = light.prevPos[i] = glow.pos[i];
            light.color[i] = light.prevColor[i] = glow.color[i] * strength;
        }
        light.radius = light.prevRadius = std::clamp(glow.size * kLightPerHeight, kDimmestReach, kFarthestReach) *
                                          std::lerp(1.0f, kPartReach, glow.spread);
        light.range = mLightRange;
        light.halo = 0.5f;
        light.castsShadow = 1;
        light.shadowNear = glow.shadowNear;
        lights[count++] = light;
    }
}

} // namespace Fast
