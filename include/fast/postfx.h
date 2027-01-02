#pragma once

#include <stdint.h>

// Experimental screen-space / shadow-map post-processing, driven by G_POSTFX markers in the display list.
// The game emits one marker per stage and owns the params; the renderer only reads them.

#define POSTFX_STAGE_WORLD_BEGIN 0 // Start capturing shadow casters
#define POSTFX_STAGE_OPAQUE_END 1  // After opaque world geometry: shadows, AO, bounce light
#define POSTFX_STAGE_WORLD_END 2   // After translucent world geometry, before the HUD: water, fog, DoF, bloom, grading
// Around a plant the game draws as a model (an actor), whose vertices then sway in the wind: params is a PostFxSway
#define POSTFX_STAGE_SWAY_BEGIN 3
#define POSTFX_STAGE_SWAY_END 4
// Around an actor's draws while TAA is on, so its vertices carry how far they moved: params is the actor, as a key
#define POSTFX_STAGE_ACTOR_BEGIN 6
#define POSTFX_STAGE_ACTOR_END 7
// Around draws the game only makes for the Shaders Off | On debug view's off side, such as the blob shadows shader
// shadows stand in for: the frame drawn with the effects on skips them
#define POSTFX_STAGE_OFF_ONLY_BEGIN 8
#define POSTFX_STAGE_OFF_ONLY_END 9
// Around the draws of an actor that draws water of its own, in both of its lists: its triangles lying flat on a water
// box's surface are water, even opaque ones
#define POSTFX_STAGE_ACTOR_WATER_BEGIN 10
#define POSTFX_STAGE_ACTOR_WATER_END 11
// Where an explosion draws, among the translucent world: params is a PostFxBlast
#define POSTFX_STAGE_BLAST 12

#define POSTFX_MAX_WATER_PLANES 16
#define POSTFX_MAX_POINT_LIGHTS 16
#define POSTFX_MAX_POINT_SHADOWS 4
#define POSTFX_MAX_SKY_STARS 16
#define POSTFX_MAX_BEAMS 2
#define POSTFX_MAX_ROOM_LIGHTS 2
// Nearest first; the renderer lights the few of them whose light may show
#define POSTFX_MAX_WINDOWS 8
// Geometry closer than pointShadowNear to a local light along any axis (a torch's own bowl or bracket) doesn't shadow
// it, within these limits
#define POSTFX_MIN_POINT_SHADOW_NEAR 1.0f
#define POSTFX_MAX_POINT_SHADOW_NEAR 30.0f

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
    POSTFX_DEBUG_LIGHT_SOURCES,
} PostFxDebugView;

// How a local light dims over its reach
typedef enum PostFxPointFalloff {
    POSTFX_FALLOFF_GAME, // The game's own: 1 - (d / reach)^2, flat near the light and gone at its reach
    POSTFX_FALLOFF_SOFT, // Inverse square past the game's radius, faded out smoothly by the reach
} PostFxPointFalloff;

typedef enum PostFxCloudStyle {
    POSTFX_CLOUDS_LAYER, // A flat sheet at the cloud height, seen from below
    POSTFX_CLOUDS_DOME,  // Rings of upright heaps around the horizon, thinning out before straight up
} PostFxCloudStyle;

// Local lights reach at most this many times their radius
#define POSTFX_MAX_POINT_RANGE 4.0f

// Colors the Light Sources debug view marks local lights with, by their place in the frame's list
static const float kPostFxDebugLightColors[POSTFX_MAX_POINT_LIGHTS][3] = {
    { 1.0f, 0.25f, 0.25f }, { 1.0f, 0.6f, 0.1f },  { 1.0f, 1.0f, 0.2f },  { 0.3f, 1.0f, 0.3f },
    { 0.2f, 0.9f, 1.0f },   { 0.35f, 0.5f, 1.0f }, { 0.75f, 0.4f, 1.0f }, { 1.0f, 0.45f, 0.8f },
    { 0.7f, 0.15f, 0.15f }, { 0.7f, 0.4f, 0.05f }, { 0.7f, 0.7f, 0.1f },  { 0.15f, 0.65f, 0.15f },
    { 0.1f, 0.6f, 0.65f },  { 0.2f, 0.3f, 0.7f },  { 0.5f, 0.25f, 0.7f }, { 0.7f, 0.3f, 0.55f },
};

// A plant the game draws as a model, which sways from its model's origin up. Vertices up to base above the origin stay
// put (a flower pot), and those height above that sway the furthest.
typedef struct PostFxSway {
    float base;   // World units
    float height; // World units
} PostFxSway;

typedef struct PostFxWaterPlane {
    float minX, minZ, maxX, maxZ;
    float y;
} PostFxWaterPlane;

// A local light (torch, flame). Its reach is radius * range (PostFxPointReach); the halo around it keeps the radius.
typedef struct PostFxPointLight {
    float pos[3];
    float color[3];
    float radius; // The game's own radius
    float range;  // How many times its radius it reaches, 1 to POSTFX_MAX_POINT_RANGE
    // Last game tick's values, blended toward pos, color and radius on interpolated frames
    float prevPos[3];
    float prevColor[3];
    float prevRadius;
    uint8_t castsShadow; // It may: the POSTFX_MAX_POINT_SHADOWS of those that matter most do
    float shadowShown;   // How much of its shadow shows, set by the renderer
    float halo;          // How strongly the air around it glows, 1 as a torch's does, 0 for not at all
    float lampRadius; // World units around it within which bright surfaces glow, as the lamp it shines from; 0 for none
    float shadowNear; // Its own pointShadowNear, 0 for the setting's
    uint8_t ofFlame;  // It may be a flame's own, so flames burning within it add no light
    uint8_t sudden;   // It goes on at once, and so do its shadows
} PostFxPointLight;

// An explosion, or the puff of flame an enemy dies in
typedef struct PostFxBlast {
    const void* key;   // Tells it from others
    float pos[3];      // Where it went off
    float velocity[3]; // World units a second
    float radius;      // World units its fire reaches
    float age;         // Seconds since it went off, as of this game tick
    float life;        // Seconds it lasts
    float seed;        // Tells its billows from others'
    float core[3];     // Its color where it is hottest, and along its edges
    float edge[3];
    float smoke;      // How much of it turns to smoke, 0 to 1
    float sparks;     // Share of the sparks it may throw, 0 to 1
    float rise;       // How fast it rises, 1 as an explosion does
    float tall;       // Its height as a share of its width
    float light;      // How brightly it lights what is around it, 0 for not at all
    float lightRange; // How many times its light's radius it reaches
} PostFxBlast;

// One of the two directional lights the game lights a scene's actors with
typedef struct PostFxRoomLight {
    float dir[3]; // Unit vector toward the light
    float color[3];
} PostFxRoomLight;

typedef struct PostFxSettings {
    uint8_t shadows;
    uint8_t ssao;
    uint8_t bounceLight;
    uint8_t water; // The game's water surfaces drawn by post-fx instead, with waves, depth and reflections
    uint8_t haze;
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
    uint8_t materialMaps;  // LabPBR normal and material maps from texture packs
    uint8_t normalMaps;    // Their "_n" maps
    uint8_t specularMaps;  // Their "_s" maps
    uint8_t parallax;      // Parallax occlusion from normal map heights
    uint8_t grass;         // Blades of grass growing from grassy ground
    uint8_t clouds;        // A drifting cloud layer that shades the ground and the air below it
    uint8_t stars;         // A twinkling star field in place of the game's own stars
    uint8_t beams;         // Searchlight beams light the air they pass through
    uint8_t windowLight;   // Daylight through windows lights the rooms inside
    uint8_t fxaa;          // Edges smoothed by their contrast, in one pass over the final image
    uint8_t sharpen;       // Contrast-adaptive sharpening of the final image
    uint8_t smoothEffects; // Shadows, AO, bounce light and the fog blended with their last frames, hiding their grain
    uint8_t taa;           // The world drawn a sub-pixel apart each frame and blended with the last ones
    uint8_t pointFalloff;  // PostFxPointFalloff
    uint8_t cloudStyle;    // PostFxCloudStyle
    uint8_t debugView;     // PostFxDebugView
    uint8_t splitView;     // Shaders Off | On: the frame is drawn twice, the left of it with the effects off
    float splitPosition;   // Share of the view's width left of the split, 0 to 1

    int32_t shadowMapSize;
    float shadowStrength;
    float shadowDistance; // World units covered by the shadow map, centered ahead of the camera
    float shadowSoftness; // PCF radius in shadow map texels
    float aoStrength;
    float aoRadius; // World units
    float bounceStrength;
    float waterReflectivity;
    float waveHeight;           // World units from a wave's trough to its crest on open water
    float waveSpeed;            // How fast the waves and caustics move, 1 for their natural pace, 0 for still
    float waveDetail;           // How short the smallest waves get up close, 0 for smooth swells only
    float waterClarity;         // World units of water a view sees through before the water's own color covers it
    float waterMaxOpacity;      // The most that color covers what lies beneath, however deep the water
    float waterCaustics;        // How strongly caustics show on the ground beneath the water, 0 for none
    float causticShore;         // World units of depth over which caustics grow from none at the waterline
    float waterGameTexture;     // How much of the game's own water texture shows over the surface, 0 for none
    uint8_t underwater;         // Seen from under the water, it fills the view with its color and its surface lets the
                                // world above show through a circle overhead
    float underwaterVisibility; // How far the view reaches through it, relative to the game's own fog under water
    float underwaterShafts;     // How brightly sun light through the waves shows in it, 0 for none
    float underwaterSpecks;     // How many specks drift in it, catching the light, 0 for none
    float underwaterWindow;     // How wide the circle overhead the world above shows through: 0 as wide as in nature,
                                // 1 the whole surface but where it is seen edge-on
    uint8_t waterfalls;         // The game's waterfalls drawn by post-fx instead, with mist where they land
    float fallStrength;         // How heavy they are: scales their white water, mist and spray; 0 hides them
    float fallSpeed;            // How fast their water falls, 1 for its natural pace, 0 for still
    float fallMist;             // How much mist rises where they land, 0 for none
    float fallDamp;             // How far around them their spray wets what it reaches, 0 for none
    float fallChurn;            // How much of the water in them, and where they land, is white, 0 for none
    uint8_t lava;               // The game's lava drawn by post-fx instead, lighting what is around it
    float lavaGlow;             // How brightly it glows, 1 as tuned
    float lavaCrust;            // How much of it has cooled to dark crust, 0 for none
    float lavaSpeed;            // How fast it moves, 1 as tuned, 0 for still
    float lavaLight;            // How strongly it lights what is around it, 0 for not at all
    float lavaRange;            // World units its light reaches
    float lavaEmbers;           // How many embers rise from it, 0 for none to 1
    float lavaShimmer;          // How much the hot air over it wavers what is behind, 0 for none
    uint8_t flames;             // The game's flames drawn by post-fx instead
    float flameGlow;            // How brightly they burn, 1 as tuned
    float flameSpeed;           // How fast they flicker, 1 as tuned, 0 for still
    float flameEmbers;          // How many embers rise from the larger ones, 0 for none to 1
    float flameShimmer;         // How much the hot air over them wavers what is behind, 0 for none
    float flameLight;           // How strongly those without a light of their own light what is around them
    float hazeStrength;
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
    float pointShadowNear; // World units around a local light that cast none of its shadow
    float puddleAmount;
    float lightningStrength;
    float mistDensity;
    float mistHeight;    // World units over which the mist thins out above the ground
    float fogDrift;      // How fast a steady wind carries the ground cover on, 0 for none
    float fogSway;       // How far it sways with the gusts that bend the grass and how fast their shapes change
    uint8_t groundCover; // A thin layer of mist lying on the ground, rolling with the wind
    uint8_t gameFog;     // The game's own fog, which blends the world toward its fog color with distance
    float coverAmount;   // Share of the ground it lies on, in banks
    float coverDensity;  // How thick a bank of it is
    float coverHeight;   // World units it reaches above the ground
    float coverWisps;    // How much its billows are torn into strands, 0 for smooth ones
    float ledgeFade;     // World units over which it thins out to nothing toward a ledge's edge, 0 for none
    float cornerPooling; // How much more of it gathers at the foot of walls, 0 for none
    float cornerReach;   // World units from a wall its pooling reaches
    uint8_t stirAir;     // Link stirs the air he moves through: the ground cover and the plants follow
    float stirStrength;  // How hard he stirs it, 1 as tuned
    uint8_t snowfall;    // Snow is drawn anew in place of the game's
    float snowAmount;    // How thickly it falls, 0 to 1
    float snowSize;      // How large its flakes are, 1 as tuned
    float snowFallSpeed; // How fast it falls, 1 as the game's does on average
    float snowFlurry;    // How far its flakes wander on the way down, 1 as tuned
    float snowWind;      // How hard the wind blows it along, 1 as tuned
    float haloStrength;
    float normalMapStrength;
    float specularStrength;   // Highlights and reflections from material maps
    float parallaxDepth;      // Surface depth that normal map heights span, relative to the default
    float grassDensity;       // Share of grassy ground that grows a clump, 0 to 1
    float grassUnderWater;    // The same under the game's water, where 0 grows none
    float grassHeight;        // World units a full-grown blade stands
    float grassWidth;         // Blade width, relative to the default
    float grassBlades;        // Blades in a full clump, 1 to 8
    float grassTaper;         // How soon blades narrow toward their tip, relative to the default
    float grassSizeVariation; // How much clumps' size follows patches of noise over the ground, 0 to 1
    float grassPatchSize;     // World units across the noise's patches
    float grassLargeClumps;   // Percent of the grid's cells that grow a large clump of their own
    float grassLargeSize;     // How much larger large clumps grow
    float grassWind;          // How far the wind sways the blades, 0 for still
    float grassDroop;         // How far grass bends down on walls, 0 (standing straight out) to 1 (tips hanging down);
                              // less the less steep it grows
    float grassDistance;      // World units from the camera that grass reaches
    uint8_t moss;             // Moss growing where growth maps ask, and on grass in scenes that grow it instead
    float mossDistance;       // World units from the camera that it reaches
    float mossCoverage;       // Share of the surface it may grow on that its clumps cover, 0 to 1
    float mossClumpSize;      // Plants across an average clump
    float mossSpacing;        // World units between neighbouring plants
    float mossSize;           // World units its blades stand
    float mossWind;           // How far the wind sways its blades, 0 for still
    uint8_t mossSurfaceColor; // Moss takes the color of the surface it grows on instead of greens of its own
    uint8_t mossForGrass;     // Moss grows instead of grass on grass floors where no growth map says what grows
    uint8_t iceCrystals;      // Ice crystals on the ground and walls where growth maps ask
    uint8_t iceOnActors;      // ...and on actors whose maps ask, not on rooms alone
    float iceDistance;        // World units from the camera that they reach
    float iceCoverage;        // Share of the crystals growth maps ask for that grow, 0 to 1
    float iceSize;            // World units an average crystal stands
    float iceOpacity;     // How much of what is behind a crystal it covers, 0 to 1; crystals in front of others add up
    float iceSpacing;     // World units between neighbouring crystals where they grow fully
    uint8_t footprints;   // Footprints dent snow, sand and dirt in place of the game's flat ones
    float footprintDepth; // How deep, 1 as tuned
    float footprintSeconds;    // How long they last
    uint8_t vines;             // Vines climbing walls where growth maps ask
    float vineDistance;        // World units from the camera that they reach
    float vineDensity;         // Share of the spots where growth maps ask for vines that root one, 0 to 1
    float vineHeight;          // World units above their floor that plants climb at most
    float vineHangDensity;     // Share of painted spots with no floor within vineHeight, or on ceilings, that hang ivy
    float vineHangLength;      // World units hanging ivy reaches down at most
    float vineHangSway;        // How far the wind swings ivy hanging in the air, 0 for still
    float vineWinding;         // How much stems curve as they climb, relative to the default
    float vineWandering;       // How far stems turn off straight up, 0 (straight) to 1 (nearly sideways)
    float vineSplits;          // Chance each of a plant's branches splits off, 0 to 1
    float vineStalkWidth;      // World units across a stalk at its root
    float vineLeafSize;        // World units a leaf reaches
    float vineLeafSpacing;     // World units between leaves along a stalk
    float vineLeafRoom;        // How far apart different stems' leaves keep, as a share of leaf size, 0 to overlap
    float vineWind;            // How far the wind moves the leaves, 0 for still
    float vineStiffness;       // How quickly leaves bounce, 0 (slowly) to 1 (quickly)
    float vineBounce;          // How much leaves bounce rather than lean with the wind, 0 to 1
    uint8_t autoPlants;        // Grass or moss grows on the game's grass floors where no growth map says what grows
    uint8_t plantSway;         // The game's own plants (flowers, bushes, tall grass) sway in the grass's wind
    float plantSwayWind;       // How far the wind sways them, 0 for still
    uint8_t wallGrass;         // Grass on walls where growth maps paint it
    uint8_t flowers;           // Flowers on the ground where growth maps paint them
    float flowerSize;          // World units an average flower stands
    float flowerSpacing;       // World units between flowers where a growth map grows them fully
    float cloudShadowStrength; // How much of the sun a cloud overhead keeps from the ground, 0 to 1
    float cloudSize;           // Size of the clouds, relative to the default
    float cloudTallness;       // How tall the dome's heaps rise, relative to the default
    float starBrightness;
    float starTwinkle; // How much the stars flicker, 0 for steady
    float beamStrength;
    float windowLightStrength;
    float windowShaftStrength; // How brightly window light shows in the air, 0 for none
    uint8_t dust;              // Dust floating indoors, seen where windows and local lights light it
    float dustAmount;          // Share of the dust there may be that floats, 0 to 1
    float dustBrightness;      // How brightly it catches the light, 1 as tuned
    float dustSize;            // How large it is, 1 as tuned
    float roomLight;           // How strongly the game's room lights shade material maps, 1 fully, 0 for not at all
    float sharpness;           // Of the sharpening, 0 to 1
} PostFxSettings;

// A star the sky always shows in the same place, brighter than the field around it
typedef struct PostFxStar {
    float dir[3]; // Unit vector, on the star sphere before it turns
    float color[3];
} PostFxStar;

// A searchlight's beam through the air: a soft tube widening from radius[0] at its origin to radius[1] at its far end
typedef struct PostFxBeam {
    float origin[3];
    float dir[3]; // Unit vector along the beam
    float length;
    float radius[2];
    float color[3]; // At its current brightness
    // Last game tick's origin and direction, blended toward them on interpolated frames
    float prevOrigin[3];
    float prevDir[3];
} PostFxBeam;

// Daylight through a window: light from one direction that only reaches what it can through the window's opening
typedef struct PostFxWindow {
    float corner[3];   // A corner of the opening
    float edges[2][3]; // Its sides from that corner: across, then up
    float dir[3];      // Unit vector toward the light, out through the opening
    float color[3];    // At its current brightness
    float reach;       // World units into the room the light carries
    float pane;        // How brightly what lies in the opening glows with it, 0 for not at all
} PostFxWindow;

// A sea of cloud around a scene that stands above the clouds: banks of heaps around its middle, rising out of a floor
// of cloud below them
typedef struct PostFxCloudSea {
    uint8_t on;
    float center[2]; // x and z of the middle the banks stand around
    // World units from the middle to the nearest and the farthest bank, and the height their heaps rise from at each
    float nearRadius;
    float farRadius;
    float nearY;
    float farY;
    float floorY;
} PostFxCloudSea;

typedef struct PostFxSky {
    float cloudCover;   // 0 for a clear sky, 1 for overcast; 0 also where the scene shows no open sky
    float cloudBaseY;   // World height of the cloud layer
    float cloudWind[2]; // World units per second the clouds drift, along x and z
    // The colors the game's own sky paints a white cloud in, and its darkest parts, this time of day
    float cloudLitColor[3];
    float cloudShadeColor[3];
    PostFxCloudSea cloudSea;
    float starAmount;   // 0 by day to 1 at night: how much of the star field shows
    float starDensity;  // Share of the full star field this sky holds
    float starTurn;     // Radians the stars have turned around the sky's pole
    uint8_t upsideDown; // The sky is drawn upside down (Stone Tower, inverted)
    int32_t numStars;
    PostFxStar stars[POSTFX_MAX_SKY_STARS];
    int32_t numBeams;
    PostFxBeam beams[POSTFX_MAX_BEAMS];
} PostFxSky;

// What Link does to the air around him this game tick: he pushes it aside as he moves, and his blade sweeps it along
typedef struct PostFxStir {
    float pos[3];          // His feet
    float vel[3];          // World units a second, over the last tick
    float radius;          // World units around him that his body pushes the air
    float floorY;          // The floor under him
    uint8_t swinging;      // His blade swept from bladeFrom to bladeTo over the last tick
    float bladeFrom[2][3]; // Base, then tip
    float bladeTo[2][3];
} PostFxStir;

// A footprint pressed into soft ground
typedef struct PostFxFootprint {
    float pos[3];     // The middle of the sole
    float length;     // World units
    float up[3];      // Unit vector, off the ground
    float depth;      // World units, before Footprint Depth; less as it fills in
    float forward[3]; // Unit vector along the ground, toward the toes
    float side;       // 1 for a left foot, -1 for a right one
} PostFxFootprint;

// The camera under water, by the game's own test, which then lights the scene with the water's light setting
typedef struct PostFxUnderwater {
    uint8_t on;
    float color[3];   // That light setting's fog color, which the water fades what lies in it toward
    float fogHalfway; // World units ahead at which that setting's fog covers half of what lies there
} PostFxUnderwater;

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
    // The scene's floors, 3 corners each: x, y, z, then 1 on a floor the game treats as grass (its footsteps rustle
    // on it) or 0. Grass only grows on drawn ground lying on a grass floor, or on any floor where the ground's growth
    // map says so.
    const float* floorTris;
    int32_t numFloorTris;
    int32_t numGrassFloorTris; // Of them
    uint32_t floorsVersion;    // Changes whenever the floors do, so ground mapped from earlier ones goes unused
    // Textures of plants the scene's rooms draw as upright cards (paths without their alt/ prefix), whose cards sway
    // from the bottom of the texture up. Kept where it is for as long as the game runs.
    const char* const* swayTextures;
    int32_t numSwayTextures;
    // The flowers growth maps can paint on the ground, one image each (paths without their alt/ prefix), in the order
    // of their kinds from kPostFxFirstFlowerKind. Kept where it is for as long as the game runs.
    const char* const* flowerTextures;
    int32_t numFlowerTextures;
    // Textures the game draws its waterfalls, and the rapids below them, with (paths without their alt/ prefix). Kept
    // where it is for as long as the game runs.
    const char* const* fallTextures;
    int32_t numFallTextures;
    // The texture of the card the game draws its flames on, kept likewise
    const char* flameTexture;
    float flameLightRange; // How many times its radius the light of a flame without one of its own reaches
    float playerPos[3];    // Where blades of grass bend away from, and whose surroundings local shadows are for
    PostFxStir stir;
    // Oldest first. Kept where it is until the next world.
    const PostFxFootprint* footprints;
    int32_t numFootprints;
    // The game's wind: the way it blows across the ground (x and z of a unit vector), and how hard, 1 at its usual
    // speed (the game keeps it to 3 at most)
    float windDir[2];
    float windStrength;

    // What the game lights a room with where no sky lights it: these shade the surfaces' maps there
    int32_t numRoomLights;
    PostFxRoomLight roomLights[POSTFX_MAX_ROOM_LIGHTS];

    float lightDir[3]; // Unit vector pointing toward the sun/moon, world space
    float lightColor[3];
    float ambientColor[3];
    float sceneLightColor[3]; // The game's own main light here: lightColor, unless roomSun puts the sun there
    uint8_t hasSun;           // Outdoors with a sky light; gates shadows and the shafts in the haze
    uint8_t roomSun;          // With hasSun: the sun shines into a room, adding to its light what openings let in
    float focusDistance;      // World units from the eye to the focus point (DoF)

    int32_t numWaterPlanes;
    PostFxWaterPlane waterPlanes[POSTFX_MAX_WATER_PLANES];
    PostFxUnderwater underwater;

    // The lava in the rooms loaded: flat, level triangles, x, y and z of each corner. Kept where they are until the
    // next world.
    const float* lavaTris;
    int32_t numLavaTris;
    float lavaFacing;     // 1 where it lies on the ground, -1 where it hangs overhead
    uint32_t lavaVersion; // Changes whenever they do

    int32_t numPointLights;
    PostFxPointLight pointLights[POSTFX_MAX_POINT_LIGHTS];

    float rain;           // 0-1, how hard it is raining right now
    float snow;           // 0-1, how hard it is snowing, 0 also while the game draws its own snow
    float wetness;        // 0-1, follows the rain slowly: surfaces take a while to soak and to dry
    float lightningFlash; // 0-1 during a lightning strike
    uint8_t stormy;       // Lightning can strike in this scene

    float mistGroundY;     // Height the ground mist settles at in a scene with no floors to lay it on
    uint8_t openSky;       // The scene shows a sky
    float dimming;         // Where no sky shows, how far everything is put in shadow from the scene's main light
    float lightningDir[3]; // Unit vector toward this strike

    PostFxSky sky;

    int32_t numWindows;
    PostFxWindow windows[POSTFX_MAX_WINDOWS];

    PostFxSettings settings;
} PostFxParams;
