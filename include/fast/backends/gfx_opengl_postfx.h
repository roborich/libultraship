#ifdef ENABLE_OPENGL
#pragma once

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

#include "gfx_opengl.h"

namespace Fast {

// Experimental deferred-style effects applied to the game framebuffer at G_POSTFX markers.
// Owns all of its GL objects and restores any GL state it touches, so the backend's state caches stay valid.
class PostFxOGL {
  public:
    void Apply(const FramebufferOGL& target, const PostFxFrame& frame);

  private:
    struct Program {
        std::string name;
        const char* vsBody = nullptr;
        const char* fsBody = nullptr;
        bool withCommon = true;
        GLuint id = 0;
        int64_t overrideMtime = -1;
        std::unordered_map<std::string, GLint> uniforms;

        GLint Loc(const char* uniform);
    };

    struct Texture {
        GLuint id = 0;
        int width = 0, height = 0;
    };

    struct Target {
        GLuint fbo = 0;
        Texture color;
        Texture color2; // Optional second and third MRT attachments
        Texture color3;
        Texture depth; // Optional depth-stencil attachment
    };

    struct SavedState {
        GLint readFbo, drawFbo, program, vao, arrayBuffer, activeTexture, depthFunc;
        GLfloat polygonOffsetFactor, polygonOffsetUnits;
        GLint viewport[4], scissorBox[4];
        GLint boundTextures[16];
        GLboolean blend, depthTest, scissorTest, cullFace, polygonOffset, depthMask;
    };

    static SavedState SaveState();
    static void RestoreState(const SavedState& s);

    void EnsureResources(int width, int height, int shadowMapSize);
    void EnsureTarget(Target& t, int width, int height, GLenum colorFormat, int colorCount, bool withDepth);
    void EnsurePointShadowMap();
    void EnsureSkyMap();
    void EnsurePrograms();
    void CompileProgram(Program& p);
    std::string LoadOverride(const std::string& name, int64_t* mtime) const;

    void CaptureScene(const FramebufferOGL& source, Target& dest);
    static float ComputeLightMatrix(const PostFxFrame& frame, const float dir[3], float radius, float depthRange,
                                    int mapSize, float m[16]);
    void BeginDepthPass();
    void EndDepthPass();
    void UploadCasters(const PostFxFrame& frame);
    void DrawCasters(const PostFxFrame& frame, const float viewProj[16], bool pointLight);
    void RenderShadowMap(const PostFxFrame& frame);
    void RenderPointShadowMaps(const PostFxFrame& frame);
    void RenderSkyMaps(const PostFxFrame& frame, bool rain, bool lightning);
    void SetPointLightUniforms(Program& p, const PostFxFrame& frame);
    void RunOpaqueStage(const FramebufferOGL& target, const PostFxFrame& frame);
    void RunFog(const PostFxFrame& frame, float mist, float haze);
    void RunWorldStage(const FramebufferOGL& target, const PostFxFrame& frame);
    GLuint RunBloom(GLuint source, const PostFxSettings& settings);
    void DumpCapture(const FramebufferOGL& target);
    void BeginTiming(int stage);
    void EndTiming(int stage);

    void UseProgram(Program& p, const PostFxFrame& frame);
    void BindTexture(int unit, GLuint texture);
    void DrawFullscreen(GLuint fbo, int width, int height);

    Program mShadowProgram{ "shadow" };
    Program mShadowCutoutProgram{ "shadow_cutout" };
    Program mLightingProgram{ "lighting" };
    Program mOpaqueCompositeProgram{ "opaque_composite" };
    Program mFogProgram{ "fog" };
    Program mWorldProgram{ "world" };
    Program mDofProgram{ "dof" };
    Program mBloomPrefilterProgram{ "bloom_prefilter" };
    Program mBloomDownProgram{ "bloom_down" };
    Program mBloomUpProgram{ "bloom_up" };
    Program mFinalProgram{ "final" };
    bool mProgramsInitialized = false;
    uint32_t mReloadCheckCounter = 0;

    GLuint mVao = 0;
    GLuint mCasterVao = 0;
    GLuint mCasterVbo = 0;
    GLuint mCutoutVao = 0;
    GLuint mCutoutVbo = 0;

    int mWidth = 0, mHeight = 0;
    Target mOpaqueScene; // color + depth copy at the opaque stage
    Target mWorldScene;  // color + depth copy at the world stage
    Target mLighting;    // MRT: AO/bounce, shadow terms and point light
    Target mFog;         // Half resolution: rgb = light scattered by mist and haze, a = transmittance
    Target mPingA, mPingB;
    std::array<Target, 5> mBloomChain;

    GLuint mShadowFbo = 0;
    Texture mShadowMap;
    bool mShadowsValid = false;
    bool mShadowFboComplete = false;
    float mLightViewProj[2][16] = {};
    float mShadowTexelWorld[2] = { 1.0f, 1.0f };
    size_t mCutoutVertCount = 0;

    // Cube faces of up to POSTFX_MAX_POINT_SHADOWS lights in one atlas: a column per face, a row per light
    GLuint mPointShadowFbo = 0;
    Texture mPointShadowMap;
    bool mPointShadowFboComplete = false;
    float mPointFaceViewProj[POSTFX_MAX_POINT_SHADOWS * 6][16] = {};
    int mPointShadowSlot[POSTFX_MAX_POINT_LIGHTS] = {}; // Atlas row per light, -1 without a shadow

    // Two orthographic depth views side by side: [0] straight down, for where rain reaches, and [1] from the
    // current lightning strike
    GLuint mSkyFbo = 0;
    Texture mSkyMap;
    bool mSkyFboComplete = false;
    float mSkyViewProj[2][16] = {};
    bool mRainMapValid = false;
    bool mLightningMapValid = false;

    uint32_t mFrame = 0;

    struct StageTimer {
        GLuint query = 0;
        bool pending = false;
        double totalMs = 0.0;
        int samples = 0;
    };
    StageTimer mTimers[2];
};

} // namespace Fast
#endif
