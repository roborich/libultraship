#pragma once

#include "fast/postfx_frame.h"

namespace Fast {

// Helpers the GL post-fx sources share

// Texture units, each read under one sampler name
enum PostFxTextureUnit {
    kUnitScene,
    kUnitDepth,
    kUnitShadowMap,
    kUnitOpaqueDepth,
    kUnitLight,
    kUnitBounce,
    kUnitPointShadow,
    kUnitPointShadowMap,
    kUnitFog,
    kUnitSkyMap,
    kUnitGBufferNormal,
    kUnitGBufferMaterial,
    kUnitGBufferSurfaceNormal,
    kUnitGBufferRelief,
    kUnitBloom,
    kUnitShadowRaw,
    kUnitKept,
    kUnitNoise,
    kUnitGrassFloor,
    kUnitCloud,
    kUnitCount,
    // The grass passes' own textures, on units their programs read nothing else from
    kUnitGroundTex0 = kUnitScene,
    kUnitGroundTex1 = kUnitDepth,
    kUnitGroundColor = kUnitScene,
    kUnitGroundData = kUnitDepth,
};

// Sets how far the bound texture's filtering stretches along a squeezed axis, up to what the driver supports
void PostFxSetAnisotropy(float wanted);

// The clump layout and constants the grass shader is compiled with, from the backend's
const char* GrassShaderDefines();

// Whether any of a box may show in a view (column-major clip matrix). A depth-clamped view flattens what lies outside
// its depth range onto it instead of dropping it, so only its sides cull.
bool PostFxBoxVisible(const float m[16], const PostFxBounds& b, bool depthClamped);

} // namespace Fast
