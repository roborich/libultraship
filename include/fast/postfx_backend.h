#pragma once

#include "fast/postfx_frame.h"

namespace Fast {

// What a rendering backend offers the post-fx effects. Backends without them return none from GetPostFx.
class PostFxBackend {
  public:
    virtual ~PostFxBackend() = default;

    virtual PostFxCaps GetPostFxCaps() = 0;
    // The wind the plants sway in, so plants moved before they draw sway with the grass
    virtual const PostFxWindState& PostFxCurrentWind() = 0;
    virtual void ApplyPostFx(int fbId, const PostFxFrame& frame) = 0;
    // Maps the frame's ground for the next frame's grass, once the world is drawn
    virtual void PreparePostFxGrass(const PostFxFrame& frame) = 0;
    // Grows grass from the mapped ground into the game framebuffer, while the opaque world's G-buffer is attached
    virtual void DrawPostFxGrass(int fbId, const PostFxFrame& frame) = 0;
    // Draws a water surface where the game was about to draw the run's water triangles, depth tested and writing depth
    virtual void DrawPostFxWater(int fbId, const PostFxFrame& frame, const PostFxWaterRun& run) = 0;
    // Whether DrawPostFxWater can draw, so the game's water may be left to it
    virtual bool CanDrawPostFxWater() = 0;
    // Draws waterfalls where the game was about to draw the run's triangles, blended over what it drew so far
    virtual void DrawPostFxFalls(int fbId, const PostFxFrame& frame, const PostFxFallRun& run) = 0;
    // Whether DrawPostFxFalls can draw, so the game's waterfalls may be left to it
    virtual bool CanDrawPostFxFalls() = 0;
    // Draws flames where the game was about to draw the run's, blended over what it drew so far
    virtual void DrawPostFxFlames(int fbId, const PostFxFrame& frame, const PostFxFlameRun& run) = 0;
    // Whether DrawPostFxFlames can draw, so the game's flames may be left to it
    virtual bool CanDrawPostFxFlames() = 0;
    // Draws an explosion over what the game drew so far
    virtual void DrawPostFxBlast(int fbId, const PostFxFrame& frame, const PostFxBlast& blast) = 0;
    // Extra render targets the opaque world draws lit models' normals and texture packs' material maps into, read by
    // the post-fx stages. The material map targets are only drawn when materialMaps is set, and the one actors' motion
    // is drawn into only when motion is. parallaxDepth is how deep normal map heights cut into surfaces, in texture
    // widths.
    virtual bool BeginPostFxGBuffer(int fbId, float parallaxDepth, bool materialMaps, bool motion) = 0;
    virtual void EndPostFxGBuffer(int fbId) = 0;
    virtual void SetPostFxGBufferWrite(bool enable) = 0;
    // While the translucent world draws: how far away the nearest surface lies that hides most of what is behind it,
    // which the game's depth buffer leaves out where such a surface doesn't write depth (tree cards), so the fog and
    // depth of field measure to it. Begun only when the world stage will read it; frame is the opaque stage's.
    virtual bool BeginPostFxTranslucentDepth(int fbId, const PostFxFrame& frame) = 0;
    virtual void EndPostFxTranslucentDepth(int fbId) = 0;
    virtual void SetPostFxTranslucentDepthWrite(bool enable) = 0;
    // The game framebuffer holds floats while the lighting runs, so light brighter than white lasts until the
    // final pass. The format takes effect at the framebuffer's next parameter update.
    virtual bool WantsFloatGameFramebuffer() = 0;
    virtual void SetFramebufferFloat(int fbId, bool enable) = 0;
    // Material maps have detail finer than the screen shows, so they keep their whole mip chain (largest level first)
    // and are filtered across it. Both act on the texture the backend last selected in that slot.
    virtual void UploadMaterialMap(const TextureMipLevel* levels, size_t count) = 0;
    // A growth map into the selected texture, without mip levels, sampled texel by texel
    virtual void UploadGrowthMap(const TextureMipLevel& level) = 0;
    virtual void SetMaterialMapWrap(int slot, uint8_t cms, uint8_t cmt) = 0;
    // What the heights of texture `tex`'s selected normal map hold
    virtual void SetNormalMapHeights(int tex, const NormalMapHeights& heights) = 0;
    // The Shaders Off | On debug view: keeps the framebuffer's image of the frame drawn with the effects off, then puts
    // it left of splitX (framebuffer pixels) over the frame drawn with them, with a line between
    virtual bool KeepSplitOff(int fbId) = 0;
    virtual void DrawSplitOff(int fbId, int splitX) = 0;
};

} // namespace Fast
