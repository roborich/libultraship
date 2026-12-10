#ifdef ENABLE_OPENGL

#include "gfx_opengl_postfx_internal.h"

#include <algorithm>

namespace Fast {

// World units of the longest wave on open water. Smaller water has shorter waves, and lower still, so calmer.
constexpr float kLongestWave = 250.0f;
// Of the waves' normalized sum, measured over many of them: the span of nearly all waves from trough to crest, which
// the Wave Height setting gives
constexpr float kWaveSpan = 0.62f;
constexpr float kTwoPi = 6.2831853f;

PostFxWaves PostFxWavesFor(float waveHeight, float waveScale) {
    return { std::max(waveHeight, 0.0f) * waveScale * waveScale / kWaveSpan, kTwoPi / (kLongestWave * waveScale) };
}

} // namespace Fast

#endif
