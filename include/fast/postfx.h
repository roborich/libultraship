#pragma once

#include <stdint.h>

// Experimental screen-space / shadow-map post-processing, driven by G_POSTFX markers in the display list.
// The game emits one marker per stage and owns the params; the renderer only reads them.

#define POSTFX_STAGE_WORLD_BEGIN 0 // Start capturing shadow casters
#define POSTFX_STAGE_OPAQUE_END 1  // After opaque world geometry: shadows, AO, bounce light
#define POSTFX_STAGE_WORLD_END 2   // After translucent world geometry, before the HUD: water, fog, DoF, bloom, grading

#define POSTFX_MAX_WATER_PLANES 16
#define POSTFX_MAX_POINT_LIGHTS 8
#define POSTFX_MAX_POINT_SHADOWS 4

typedef enum PostFxDebugView {
    POSTFX_DEBUG_NONE,
    POSTFX_DEBUG_SHADOW,
    POSTFX_DEBUG_AO,
    POSTFX_DEBUG_GI,
    POSTFX_DEBUG_NORMALS,
    POSTFX_DEBUG_WORLD_POS,
    POSTFX_DEBUG_WATER,
    POSTFX_DEBUG_SHADOW_MAP,
    POSTFX_DEBUG_POINT_LIGHTS,
    POSTFX_DEBUG_WETNESS,
    POSTFX_DEBUG_FOG,
    POSTFX_DEBUG_MATERIALS,
} PostFxDebugView;

typedef struct PostFxWaterPlane {
    float minX, minZ, maxX, maxZ;
    float y;
} PostFxWaterPlane;

// A local light (torch, flame) using the game's falloff: color * (1 - (distance / radius)^2)
typedef struct PostFxPointLight {
    float pos[3];
    float color[3];
    float radius;
    // Last game tick's values, blended toward pos, color and radius on interpolated frames
    float prevPos[3];
    float prevColor[3];
    float prevRadius;
    uint8_t castsShadow; // At most POSTFX_MAX_POINT_SHADOWS lights per frame
} PostFxPointLight;

typedef struct PostFxSettings {
    uint8_t shadows;
    uint8_t ssao;
    uint8_t bounceLight;
    uint8_t water;
    uint8_t godRays;
    uint8_t depthOfField;
    uint8_t bloom;
    uint8_t grading;
    uint8_t vignette;
    uint8_t pointLights;
    uint8_t pointShadows;
    uint8_t wetSurfaces;
    uint8_t lightning;
    uint8_t groundMist;
    uint8_t lightHalos;
    uint8_t materialMaps; // LabPBR normal and material maps from texture packs
    uint8_t normalMaps;   // Their "_n" maps
    uint8_t specularMaps; // Their "_s" maps
    uint8_t parallax;     // Parallax occlusion from normal map heights
    uint8_t grass;        // Blades of grass growing from grassy ground
    uint8_t debugView;    // PostFxDebugView

    int32_t shadowMapSize;
    float shadowStrength;
    float shadowDistance; // World units covered by the shadow map, centered ahead of the camera
    float shadowSoftness; // PCF radius in shadow map texels
    float aoStrength;
    float aoRadius; // World units
    float bounceStrength;
    float waterReflectivity;
    float waterWaves;
    float godRayStrength;
    float dofStrength;
    float dofFocusRange; // World units around the focus distance kept sharp
    float bloomStrength;
    float bloomThreshold;
    float exposure;
    float contrast;
    float saturation;
    float warmth;
    float vignetteStrength;
    float pointLightStrength;
    float puddleAmount;
    float lightningStrength;
    float mistDensity;
    float mistHeight; // World units over which the mist thins out above the ground
    float haloStrength;
    float normalMapStrength;
    float specularStrength;   // Highlights and reflections from material maps
    float parallaxDepth;      // Surface depth that normal map heights span, relative to the default
    float grassDensity;       // Share of grassy ground that grows a clump, 0 to 1
    float grassHeight;        // World units a full-grown blade stands
    float grassWidth;         // Blade width, relative to the default
    float grassBlades;        // Blades in a full clump, 1 to 8
    float grassTaper;         // How soon blades narrow toward their tip, relative to the default
    float grassSizeVariation; // How much clumps' size follows patches of noise over the ground, 0 to 1
    float grassPatchSize;     // World units across the noise's patches
    float grassLargeClumps;   // Percent of the grid's cells that grow a large clump of their own
    float grassLargeSize;     // How much larger large clumps grow
    float grassWind;          // How far the wind sways the blades, 0 for still
    float grassDistance;      // World units from the camera that grass reaches
} PostFxSettings;

typedef struct PostFxParams {
    // Mtx* used for the main camera's projection and viewing matrices this frame. Resolved through the frame
    // interpolation replacements so the post passes match the geometry exactly.
    const void* projectionMtx;
    const void* viewingMtx;
    // The camera-facing billboard matrices. Geometry drawn with them turns with the camera, so it can't cast a
    // stable point light shadow.
    const void* billboardMtx;
    uint32_t billboardMtxBytes;
    // The matrix the scene's rooms are drawn with. Upward-facing surfaces drawn with it are the ground grass grows on.
    const void* groundMtx;
    // The scene's floors the game treats as grass (its footsteps rustle on them), x y z per corner, 3 corners each.
    // Grass only grows on drawn ground lying on one of them.
    const float* grassFloorTris;
    int32_t numGrassFloorTris;
    uint32_t grassFloorsVersion; // Changes whenever the floors do, so ground mapped from earlier ones goes unused
    float playerPos[3];          // Where blades of grass bend away from

    float lightDir[3]; // Unit vector pointing toward the sun/moon, world space
    float lightColor[3];
    float ambientColor[3];
    uint8_t hasSun;      // Outdoors with a sky light; gates shadows and god rays
    float focusDistance; // World units from the eye to the focus point (DoF)

    int32_t numWaterPlanes;
    PostFxWaterPlane waterPlanes[POSTFX_MAX_WATER_PLANES];

    int32_t numPointLights;
    PostFxPointLight pointLights[POSTFX_MAX_POINT_LIGHTS];

    float rain;           // 0-1, how hard it is raining right now
    float wetness;        // 0-1, follows the rain slowly: surfaces take a while to soak and to dry
    float lightningFlash; // 0-1 during a lightning strike
    uint8_t stormy;       // Lightning can strike in this scene

    float mist;            // 0-1, how misty this scene is at this time of day
    float mistGroundY;     // Height the ground mist settles at
    float haze;            // 0-1, how much the air glows around local lights
    float lightningDir[3]; // Unit vector toward this strike

    PostFxSettings settings;
} PostFxParams;
