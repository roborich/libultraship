#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_shaders.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <sys/stat.h>

#include <spdlog/spdlog.h>

namespace Fast {

namespace {

#ifdef __APPLE__
constexpr const char* kVersionHeader = "#version 410 core\n";
#elif defined(USE_OPENGLES)
constexpr const char* kVersionHeader =
    "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2DShadow;\n";
#else
constexpr const char* kVersionHeader = "#version 330 core\n";
#endif

constexpr int kUnitScene = 0;
constexpr int kUnitDepth = 1;
constexpr int kUnitShadowMap = 2;
constexpr int kUnitAux0 = 3;
constexpr int kUnitAux1 = 4;
constexpr int kUnitBloom = 5;
constexpr int kUnitShadowRaw = 6;
constexpr int kUnitPointShadowMap = 7;
constexpr int kUnitAux2 = 8;
constexpr int kUnitSkyMap = 9;
constexpr int kSavedUnits = 10;
constexpr int kCascades = 2;
constexpr int kSkyMapSize = 1024;
constexpr int kSkyRain = 0;
constexpr int kSkyLightning = 1;
constexpr float kRainMapRadius = 1500.0f;
constexpr float kLightningMapRadius = 2500.0f;
// How far above and below the area they cover the sky map views reach, so far-off sky objects (the Moon) are clipped
constexpr float kSkyMapDepthRange = 3000.0f;
constexpr int kCubeFaces = 6;
constexpr int kPointFaceSize = 512;
// Faces are slightly wider than 90 degrees so filtering near a face's edge stays inside it
constexpr float kPointFaceTanHalfFov = 1.1f;
// Geometry this close to a light (a torch's own bowl or bracket) doesn't shadow it
constexpr float kPointShadowNear = 30.0f;

struct Vec3 {
    float x, y, z;
};

Vec3 Sub(Vec3 a, Vec3 b) {
    return { a.x - b.x, a.y - b.y, a.z - b.z };
}

float Dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

Vec3 Cross(Vec3 a, Vec3 b) {
    return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x };
}

Vec3 Normalize(Vec3 v) {
    float len = std::sqrt(Dot(v, v));
    return len > 1e-6f ? Vec3{ v.x / len, v.y / len, v.z / len } : Vec3{ 0.0f, 1.0f, 0.0f };
}

// Row-vector unprojection, matching how the interpreter builds clipToWorld
Vec3 Unproject(const float clipToWorld[4][4], float x, float y, float z) {
    float h[4];
    for (int j = 0; j < 4; j++) {
        h[j] = x * clipToWorld[0][j] + y * clipToWorld[1][j] + z * clipToWorld[2][j] + clipToWorld[3][j];
    }
    return { h[0] / h[3], h[1] / h[3], h[2] / h[3] };
}

GLuint CompileStage(GLenum type, const std::string& source, const std::string& name) {
    GLuint shader = glCreateShader(type);
    const char* src = source.c_str();
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        SPDLOG_ERROR("PostFx: failed to compile {} {} shader:\n{}", name,
                     type == GL_VERTEX_SHADER ? "vertex" : "fragment", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

void CreateTexture(GLuint& id, GLenum internalFormat, GLenum format, GLenum type, int width, int height, GLint filter) {
    if (id == 0) {
        glGenTextures(1, &id);
    }
    glBindTexture(GL_TEXTURE_2D, id);
    glTexImage2D(GL_TEXTURE_2D, 0, internalFormat, width, height, 0, format, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

} // namespace

GLint PostFxOGL::Program::Loc(const char* uniform) {
    auto it = uniforms.find(uniform);
    if (it != uniforms.end()) {
        return it->second;
    }
    GLint loc = glGetUniformLocation(id, uniform);
    uniforms.emplace(uniform, loc);
    return loc;
}

PostFxOGL::SavedState PostFxOGL::SaveState() {
    SavedState s{};
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s.readFbo);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s.drawFbo);
    glGetIntegerv(GL_CURRENT_PROGRAM, &s.program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s.vao);
    glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &s.arrayBuffer);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &s.activeTexture);
    glGetIntegerv(GL_VIEWPORT, s.viewport);
    glGetIntegerv(GL_SCISSOR_BOX, s.scissorBox);
    glGetIntegerv(GL_DEPTH_FUNC, &s.depthFunc);
    glGetFloatv(GL_POLYGON_OFFSET_FACTOR, &s.polygonOffsetFactor);
    glGetFloatv(GL_POLYGON_OFFSET_UNITS, &s.polygonOffsetUnits);
    for (int i = 0; i < kSavedUnits; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &s.boundTextures[i]);
    }
    s.blend = glIsEnabled(GL_BLEND);
    s.depthTest = glIsEnabled(GL_DEPTH_TEST);
    s.scissorTest = glIsEnabled(GL_SCISSOR_TEST);
    s.cullFace = glIsEnabled(GL_CULL_FACE);
    s.polygonOffset = glIsEnabled(GL_POLYGON_OFFSET_FILL);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &s.depthMask);
    return s;
}

static void SetEnabled(GLenum cap, GLboolean enabled) {
    if (enabled) {
        glEnable(cap);
    } else {
        glDisable(cap);
    }
}

void PostFxOGL::RestoreState(const SavedState& s) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s.readFbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s.drawFbo);
    glUseProgram(s.program);
    glBindVertexArray(s.vao);
    glBindBuffer(GL_ARRAY_BUFFER, s.arrayBuffer);
    for (int i = 0; i < kSavedUnits; i++) {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(GL_TEXTURE_2D, s.boundTextures[i]);
    }
    glActiveTexture(s.activeTexture);
    glViewport(s.viewport[0], s.viewport[1], s.viewport[2], s.viewport[3]);
    glScissor(s.scissorBox[0], s.scissorBox[1], s.scissorBox[2], s.scissorBox[3]);
    glDepthFunc(s.depthFunc);
    glPolygonOffset(s.polygonOffsetFactor, s.polygonOffsetUnits);
    glDepthMask(s.depthMask);
    SetEnabled(GL_BLEND, s.blend);
    SetEnabled(GL_DEPTH_TEST, s.depthTest);
    SetEnabled(GL_SCISSOR_TEST, s.scissorTest);
    SetEnabled(GL_CULL_FACE, s.cullFace);
    SetEnabled(GL_POLYGON_OFFSET_FILL, s.polygonOffset);
}

std::string PostFxOGL::LoadOverride(const std::string& name, int64_t* mtime) const {
    const char* dir = std::getenv("LUS_POSTFX_SHADER_DIR");
    *mtime = -1;
    if (dir == nullptr) {
        return {};
    }
    std::string path = std::string(dir) + "/" + name + ".glsl";
    struct stat st;
    if (stat(path.c_str(), &st) != 0) {
        return {};
    }
    std::ifstream file(path);
    std::stringstream ss;
    ss << file.rdbuf();
    *mtime = (int64_t)st.st_mtime;
    return ss.str();
}

void PostFxOGL::CompileProgram(Program& p) {
    int64_t mtime;
    std::string fsBody = LoadOverride(p.name, &mtime);
    if (fsBody.empty()) {
        fsBody = p.fsBody;
    }
    p.overrideMtime = mtime;

    std::string vs = std::string(kVersionHeader) + p.vsBody;
    std::string fs = std::string(kVersionHeader) + (p.withCommon ? PostFxShaders::kPostFxCommon : "") + fsBody;

    GLuint vsId = CompileStage(GL_VERTEX_SHADER, vs, p.name);
    GLuint fsId = CompileStage(GL_FRAGMENT_SHADER, fs, p.name);
    if (vsId == 0 || fsId == 0) {
        glDeleteShader(vsId);
        glDeleteShader(fsId);
        return;
    }

    GLuint program = glCreateProgram();
    glAttachShader(program, vsId);
    glAttachShader(program, fsId);
    glBindAttribLocation(program, 0, "aPos");
    glBindAttribLocation(program, 1, "aUv");
    glBindAttribLocation(program, 2, "aClamp");
    glLinkProgram(program);
    glDeleteShader(vsId);
    glDeleteShader(fsId);

    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[4096];
        glGetProgramInfoLog(program, sizeof(log), nullptr, log);
        SPDLOG_ERROR("PostFx: failed to link {}:\n{}", p.name, log);
        glDeleteProgram(program);
        return;
    }

    // Keep the previous program on failure so a bad hot-reload doesn't blank the screen
    if (p.id != 0) {
        glDeleteProgram(p.id);
    }
    p.id = program;
    p.uniforms.clear();
}

void PostFxOGL::EnsurePrograms() {
    Program* programs[] = { &mShadowProgram,    &mShadowCutoutProgram, &mLightingProgram, &mOpaqueCompositeProgram,
                            &mFogProgram,       &mWorldProgram,        &mDofProgram,      &mBloomPrefilterProgram,
                            &mBloomDownProgram, &mBloomUpProgram,      &mFinalProgram };

    if (!mProgramsInitialized) {
        mShadowProgram.vsBody = PostFxShaders::kShadowVs;
        mShadowProgram.fsBody = PostFxShaders::kShadowFs;
        mShadowProgram.withCommon = false;
        mShadowCutoutProgram.vsBody = PostFxShaders::kShadowCutoutVs;
        mShadowCutoutProgram.fsBody = PostFxShaders::kShadowCutoutFs;
        mShadowCutoutProgram.withCommon = false;
        mLightingProgram.fsBody = PostFxShaders::kLightingFs;
        mOpaqueCompositeProgram.fsBody = PostFxShaders::kOpaqueCompositeFs;
        mFogProgram.fsBody = PostFxShaders::kFogFs;
        mWorldProgram.fsBody = PostFxShaders::kWorldFs;
        mDofProgram.fsBody = PostFxShaders::kDofFs;
        mBloomPrefilterProgram.fsBody = PostFxShaders::kBloomPrefilterFs;
        mBloomDownProgram.fsBody = PostFxShaders::kBloomDownFs;
        mBloomUpProgram.fsBody = PostFxShaders::kBloomUpFs;
        mFinalProgram.fsBody = PostFxShaders::kFinalFs;
        for (Program* p : programs) {
            if (p->vsBody == nullptr) {
                p->vsBody = PostFxShaders::kFullscreenVs;
            }
            CompileProgram(*p);
        }
        mProgramsInitialized = true;
        return;
    }

    // Hot reload overridden shaders roughly twice a second
    if (std::getenv("LUS_POSTFX_SHADER_DIR") == nullptr || (++mReloadCheckCounter % 30) != 0) {
        return;
    }
    for (Program* p : programs) {
        int64_t mtime;
        LoadOverride(p->name, &mtime);
        if (mtime != p->overrideMtime) {
            SPDLOG_INFO("PostFx: reloading {}", p->name);
            CompileProgram(*p);
        }
    }
}

void PostFxOGL::EnsureTarget(Target& t, int width, int height, GLenum colorFormat, int colorCount, bool withDepth) {
    if (t.fbo != 0 && t.color.width == width && t.color.height == height) {
        return;
    }
    if (t.fbo == 0) {
        glGenFramebuffers(1, &t.fbo);
    }

    GLenum type = colorFormat == GL_RGBA16F ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE;
    GLenum format = colorFormat == GL_RGB8 ? GL_RGB : GL_RGBA;
    CreateTexture(t.color.id, colorFormat, format, type, width, height, GL_LINEAR);
    t.color.width = width;
    t.color.height = height;

    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.color.id, 0);

    Texture* extra[] = { &t.color2, &t.color3 };
    for (int i = 1; i < colorCount; i++) {
        Texture& tex = *extra[i - 1];
        CreateTexture(tex.id, colorFormat, format, type, width, height, GL_NEAREST);
        tex.width = width;
        tex.height = height;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, tex.id, 0);
    }
    if (colorCount > 1) {
        const GLenum buffers[3] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2 };
        glDrawBuffers(colorCount, buffers);
    }

    if (withDepth) {
        CreateTexture(t.depth.id, GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, width, height,
                      GL_NEAREST);
        t.depth.width = width;
        t.depth.height = height;
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_TEXTURE_2D, t.depth.id, 0);
    }

    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        SPDLOG_ERROR("PostFx: incomplete framebuffer 0x{:x}", status);
    }
}

void PostFxOGL::EnsureResources(int width, int height, int shadowMapSize) {
    if (mVao == 0) {
        glGenVertexArrays(1, &mVao);
        glGenVertexArrays(1, &mCasterVao);
        glGenBuffers(1, &mCasterVbo);
        glBindVertexArray(mCasterVao);
        glBindBuffer(GL_ARRAY_BUFFER, mCasterVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), nullptr);

        glGenVertexArrays(1, &mCutoutVao);
        glGenBuffers(1, &mCutoutVbo);
        glBindVertexArray(mCutoutVao);
        glBindBuffer(GL_ARRAY_BUFFER, mCutoutVbo);
        glEnableVertexAttribArray(0);
        const GLsizei stride = kPostFxCutoutVertexFloats * sizeof(float);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride, (void*)(3 * sizeof(float)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, stride, (void*)(5 * sizeof(float)));
    }

    // Scene copies match the game framebuffer's RGB8 so multisampled framebuffers can resolve into them
    EnsureTarget(mOpaqueScene, width, height, GL_RGB8, 1, true);
    EnsureTarget(mWorldScene, width, height, GL_RGB8, 1, true);
    EnsureTarget(mLighting, std::max(width / 2, 1), std::max(height / 2, 1), GL_RGBA16F, 3, false);
    EnsureTarget(mFog, std::max(width / 2, 1), std::max(height / 2, 1), GL_RGBA16F, 1, false);
    EnsureTarget(mPingA, width, height, GL_RGBA16F, 1, false);
    EnsureTarget(mPingB, width, height, GL_RGBA16F, 1, false);
    int bw = width, bh = height;
    for (Target& t : mBloomChain) {
        bw = std::max(bw / 2, 1);
        bh = std::max(bh / 2, 1);
        EnsureTarget(t, bw, bh, GL_RGBA16F, 1, false);
    }
    mWidth = width;
    mHeight = height;

    // Both cascades sit side by side, so the atlas is twice as wide as one cascade
    GLint maxSize = 4096;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
    shadowMapSize = std::clamp(shadowMapSize, 512, std::min(8192, (int)maxSize / kCascades));
    if (mShadowMap.height != shadowMapSize) {
        if (mShadowFbo == 0) {
            glGenFramebuffers(1, &mShadowFbo);
        }
        CreateTexture(mShadowMap.id, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT,
                      shadowMapSize * kCascades, shadowMapSize, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
        mShadowMap.width = shadowMapSize * kCascades;
        mShadowMap.height = shadowMapSize;
        glBindFramebuffer(GL_FRAMEBUFFER, mShadowFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, mShadowMap.id, 0);
        const GLenum none = GL_NONE;
        glDrawBuffers(1, &none);
        glReadBuffer(GL_NONE);
        mShadowFboComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        if (!mShadowFboComplete) {
            SPDLOG_ERROR("PostFx: shadow map {}x{} could not be allocated", mShadowMap.width, mShadowMap.height);
        }
    }
}

void PostFxOGL::CaptureScene(const FramebufferOGL& source, Target& dest) {
    glBindFramebuffer(GL_READ_FRAMEBUFFER, source.fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dest.fbo);
    glBlitFramebuffer(0, 0, source.width, source.height, 0, 0, dest.color.width, dest.color.height, GL_COLOR_BUFFER_BIT,
                      GL_NEAREST);
    glBlitFramebuffer(0, 0, source.width, source.height, 0, 0, dest.color.width, dest.color.height,
                      GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT, GL_NEAREST);
}

// Orthographic view from a direct light (pointing toward it) around the region ahead of the camera, snapped to whole
// texels so shadows don't crawl. Returns the size of one shadow map texel in world units.
float PostFxOGL::ComputeLightMatrix(const PostFxFrame& frame, const float dir[3], float radius, float depthRange,
                                    int mapSize, float m[16]) {
    Vec3 l = Normalize({ dir[0], dir[1], dir[2] });
    Vec3 eye = { frame.eye[0], frame.eye[1], frame.eye[2] };
    Vec3 forward = Normalize(Sub(Unproject(frame.clipToWorld, 0.0f, 0.0f, 1.0f), eye));

    Vec3 center = { eye.x + forward.x * radius * 0.6f, eye.y + forward.y * radius * 0.6f,
                    eye.z + forward.z * radius * 0.6f };

    Vec3 up = std::fabs(l.y) < 0.99f ? Vec3{ 0.0f, 1.0f, 0.0f } : Vec3{ 1.0f, 0.0f, 0.0f };
    Vec3 x = Normalize(Cross(up, l));
    Vec3 y = Cross(l, x);

    float texel = 2.0f * radius / (float)mapSize;
    float cx = std::floor(Dot(center, x) / texel) * texel;
    float cy = std::floor(Dot(center, y) / texel) * texel;
    float cz = Dot(center, l);

    // Column-major for GLSL: m[col * 4 + row]
    std::fill(m, m + 16, 0.0f);
    m[0] = x.x / radius;
    m[4] = x.y / radius;
    m[8] = x.z / radius;
    m[12] = -cx / radius;
    m[1] = y.x / radius;
    m[5] = y.y / radius;
    m[9] = y.z / radius;
    m[13] = -cy / radius;
    m[2] = -l.x / depthRange;
    m[6] = -l.y / depthRange;
    m[10] = -l.z / depthRange;
    m[14] = cz / depthRange;
    m[15] = 1.0f;
    return texel;
}

// Perspective view from a point light down one cube face axis (+X, -X, +Y, -Y, +Z, -Z), column-major for GLSL
static void CubeFaceViewProj(Vec3 eye, int face, float tanHalfFov, float zNear, float zFar, float m[16]) {
    static const Vec3 kForward[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const Vec3 kUp[6] = { { 0, -1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }, { 0, -1, 0 }, { 0, -1, 0 } };
    Vec3 f = kForward[face];
    Vec3 r = Normalize(Cross(f, kUp[face]));
    Vec3 u = Cross(r, f);

    // Rows of the view matrix, then the projection applied to them
    const float view[3][4] = { { r.x, r.y, r.z, -Dot(r, eye) },
                               { u.x, u.y, u.z, -Dot(u, eye) },
                               { -f.x, -f.y, -f.z, Dot(f, eye) } };
    float a = (zFar + zNear) / (zNear - zFar);
    float b = 2.0f * zFar * zNear / (zNear - zFar);
    for (int col = 0; col < 4; col++) {
        float w = col == 3 ? 1.0f : 0.0f;
        m[col * 4 + 0] = view[0][col] / tanHalfFov;
        m[col * 4 + 1] = view[1][col] / tanHalfFov;
        m[col * 4 + 2] = a * view[2][col] + b * w;
        m[col * 4 + 3] = -view[2][col];
    }
}

void PostFxOGL::BeginDepthPass() {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 4.0f);
}

void PostFxOGL::EndDepthPass() {
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
}

void PostFxOGL::RenderShadowMap(const PostFxFrame& frame) {
    mShadowsValid = false;
    if ((frame.casterVertCount == 0 && frame.cutoutBatchCount == 0) || mShadowProgram.id == 0 || !mShadowFboComplete) {
        return;
    }
    float farRadius = std::max(frame.params->settings.shadowDistance * 0.5f, 400.0f);
    const float radii[kCascades] = { farRadius * 0.25f, farRadius };
    for (int c = 0; c < kCascades; c++) {
        mShadowTexelWorld[c] = ComputeLightMatrix(frame, frame.params->lightDir, radii[c], radii[c] + 4000.0f,
                                                  mShadowMap.height, mLightViewProj[c]);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, mShadowFbo);
    glViewport(0, 0, mShadowMap.width, mShadowMap.height);
    BeginDepthPass();

    int size = mShadowMap.height;
    for (int c = 0; c < kCascades; c++) {
        glViewport(c * size, 0, size, size);
        DrawCasters(frame, mLightViewProj[c], false);
    }

    EndDepthPass();
    glBindVertexArray(mVao);
    mShadowsValid = true;
}

// Uploads this frame's captured casters once for every shadow pass that draws them
void PostFxOGL::UploadCasters(const PostFxFrame& frame) {
    glBindBuffer(GL_ARRAY_BUFFER, mCasterVbo);
    glBufferData(GL_ARRAY_BUFFER, frame.casterVertCount * 3 * sizeof(float), frame.casterTris, GL_STREAM_DRAW);
    mCutoutVertCount = 0;
    if (frame.cutoutBatchCount > 0) {
        const PostFxCutoutBatch& last = frame.cutoutBatches[frame.cutoutBatchCount - 1];
        mCutoutVertCount = last.firstVert + last.vertCount;
        glBindBuffer(GL_ARRAY_BUFFER, mCutoutVbo);
        glBufferData(GL_ARRAY_BUFFER, mCutoutVertCount * kPostFxCutoutVertexFloats * sizeof(float), frame.cutoutVerts,
                     GL_STREAM_DRAW);
    }
}

// Solid casters, then alpha-tested ones texture by texture, into the current depth viewport. A point light skips
// camera-facing billboards and only sees solid front faces, so a light set inside a model (a lamp post, a brazier)
// isn't blocked by it.
void PostFxOGL::DrawCasters(const PostFxFrame& frame, const float viewProj[16], bool pointLight) {
    glUseProgram(mShadowProgram.id);
    glUniformMatrix4fv(mShadowProgram.Loc("uLightViewProj"), 1, GL_FALSE, viewProj);
    glBindVertexArray(mCasterVao);
    if (pointLight) {
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
    }
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(pointLight ? frame.pointCasterVertCount : frame.casterVertCount));
    glDisable(GL_CULL_FACE);

    if (mCutoutVertCount == 0 || mShadowCutoutProgram.id == 0) {
        return;
    }
    glUseProgram(mShadowCutoutProgram.id);
    glUniformMatrix4fv(mShadowCutoutProgram.Loc("uLightViewProj"), 1, GL_FALSE, viewProj);
    glUniform1i(mShadowCutoutProgram.Loc("uTex"), kUnitScene);
    glBindVertexArray(mCutoutVao);
    for (size_t i = 0; i < frame.cutoutBatchCount; i++) {
        const PostFxCutoutBatch& batch = frame.cutoutBatches[i];
        if (pointLight && batch.billboard) {
            continue;
        }
        BindTexture(kUnitScene, batch.textureId);
        glDrawArrays(GL_TRIANGLES, (GLint)batch.firstVert, (GLsizei)batch.vertCount);
    }
}

void PostFxOGL::EnsurePointShadowMap() {
    if (mPointShadowFbo != 0) {
        return;
    }
    glGenFramebuffers(1, &mPointShadowFbo);
    mPointShadowMap.width = kPointFaceSize * kCubeFaces;
    mPointShadowMap.height = kPointFaceSize * POSTFX_MAX_POINT_SHADOWS;
    CreateTexture(mPointShadowMap.id, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, mPointShadowMap.width,
                  mPointShadowMap.height, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glBindFramebuffer(GL_FRAMEBUFFER, mPointShadowFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, mPointShadowMap.id, 0);
    const GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    mPointShadowFboComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!mPointShadowFboComplete) {
        SPDLOG_ERROR("PostFx: point shadow map could not be allocated");
    }
}

void PostFxOGL::EnsureSkyMap() {
    if (mSkyFbo != 0) {
        return;
    }
    glGenFramebuffers(1, &mSkyFbo);
    mSkyMap.width = kSkyMapSize * 2;
    mSkyMap.height = kSkyMapSize;
    CreateTexture(mSkyMap.id, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, mSkyMap.width, mSkyMap.height,
                  GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    glBindFramebuffer(GL_FRAMEBUFFER, mSkyFbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, mSkyMap.id, 0);
    const GLenum none = GL_NONE;
    glDrawBuffers(1, &none);
    glReadBuffer(GL_NONE);
    mSkyFboComplete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!mSkyFboComplete) {
        SPDLOG_ERROR("PostFx: sky map could not be allocated");
    }
}

// Where rain falls (straight down) and what the lightning strike lights, each into its half of the sky map
void PostFxOGL::RenderSkyMaps(const PostFxFrame& frame, bool rain, bool lightning) {
    mRainMapValid = false;
    mLightningMapValid = false;
    if (!mSkyFboComplete || mShadowProgram.id == 0) {
        return;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, mSkyFbo);
    glViewport(0, 0, mSkyMap.width, mSkyMap.height);
    BeginDepthPass();
    // The game's renderer clamps depth instead of clipping, which would flatten the sky's contents onto these maps
    GLboolean depthClamp = glIsEnabled(GL_DEPTH_CLAMP);
    glDisable(GL_DEPTH_CLAMP);
    if (rain) {
        const float down[3] = { 0.0f, 1.0f, 0.0f };
        ComputeLightMatrix(frame, down, kRainMapRadius, kSkyMapDepthRange, kSkyMapSize, mSkyViewProj[kSkyRain]);
        glViewport(kSkyRain * kSkyMapSize, 0, kSkyMapSize, kSkyMapSize);
        DrawCasters(frame, mSkyViewProj[kSkyRain], false);
        mRainMapValid = true;
    }
    if (lightning) {
        ComputeLightMatrix(frame, frame.params->lightningDir, kLightningMapRadius, kSkyMapDepthRange, kSkyMapSize,
                           mSkyViewProj[kSkyLightning]);
        glViewport(kSkyLightning * kSkyMapSize, 0, kSkyMapSize, kSkyMapSize);
        DrawCasters(frame, mSkyViewProj[kSkyLightning], false);
        mLightningMapValid = true;
    }
    if (depthClamp) {
        glEnable(GL_DEPTH_CLAMP);
    }
    EndDepthPass();
    glBindVertexArray(mVao);
}

// One perspective view per cube face for every shadowed light, rendered into its row of the atlas
void PostFxOGL::RenderPointShadowMaps(const PostFxFrame& frame) {
    std::fill(std::begin(mPointShadowSlot), std::end(mPointShadowSlot), -1);
    EnsurePointShadowMap();
    if (!mPointShadowFboComplete || mShadowProgram.id == 0) {
        return;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, mPointShadowFbo);
    glViewport(0, 0, mPointShadowMap.width, mPointShadowMap.height);
    BeginDepthPass();

    int slot = 0;
    for (int i = 0; i < frame.numPointLights && slot < POSTFX_MAX_POINT_SHADOWS; i++) {
        const PostFxPointLight& light = frame.pointLights[i];
        if (!light.castsShadow) {
            continue;
        }
        Vec3 pos = { light.pos[0], light.pos[1], light.pos[2] };
        for (int face = 0; face < kCubeFaces; face++) {
            float* m = mPointFaceViewProj[slot * kCubeFaces + face];
            CubeFaceViewProj(pos, face, kPointFaceTanHalfFov, kPointShadowNear, std::max(light.radius, 100.0f), m);
            glViewport(face * kPointFaceSize, slot * kPointFaceSize, kPointFaceSize, kPointFaceSize);
            DrawCasters(frame, m, true);
        }
        mPointShadowSlot[i] = slot++;
    }

    EndDepthPass();
    glBindVertexArray(mVao);
}

void PostFxOGL::SetPointLightUniforms(Program& p, const PostFxFrame& frame) {
    float pos[POSTFX_MAX_POINT_LIGHTS * 3], color[POSTFX_MAX_POINT_LIGHTS * 3], radius[POSTFX_MAX_POINT_LIGHTS];
    int count = frame.params->settings.pointLights ? frame.numPointLights : 0;
    for (int i = 0; i < count; i++) {
        const PostFxPointLight& light = frame.pointLights[i];
        std::copy(light.pos, light.pos + 3, pos + i * 3);
        std::copy(light.color, light.color + 3, color + i * 3);
        radius[i] = light.radius;
    }
    glUniform1i(p.Loc("uPointCount"), count);
    if (count == 0) {
        return;
    }
    glUniform3fv(p.Loc("uPointPos"), count, pos);
    glUniform3fv(p.Loc("uPointColor"), count, color);
    glUniform1fv(p.Loc("uPointRadius"), count, radius);
    glUniform1iv(p.Loc("uPointSlot"), count, mPointShadowSlot);
    glUniformMatrix4fv(p.Loc("uPointFaceViewProj"), POSTFX_MAX_POINT_SHADOWS * kCubeFaces, GL_FALSE,
                       &mPointFaceViewProj[0][0]);
}

void PostFxOGL::UseProgram(Program& p, const PostFxFrame& frame) {
    const PostFxParams* params = frame.params;
    glUseProgram(p.id);
    glUniformMatrix4fv(p.Loc("uViewProj"), 1, GL_FALSE, &frame.viewProj[0][0]);
    glUniformMatrix4fv(p.Loc("uClipToWorld"), 1, GL_FALSE, &frame.clipToWorld[0][0]);
    glUniform3fv(p.Loc("uEye"), 1, frame.eye);
    glUniform4f(p.Loc("uViewport"), (float)frame.viewport[0], (float)frame.viewport[1], (float)frame.viewport[2],
                (float)frame.viewport[3]);
    glUniform2f(p.Loc("uTexSize"), (float)mWidth, (float)mHeight);
    glUniform1f(p.Loc("uFogMul"), frame.fogMul);
    glUniform1f(p.Loc("uFogOffset"), frame.fogOffset);
    glUniform3fv(p.Loc("uFogColor"), 1, frame.fogColor);
    glUniform1f(p.Loc("uTime"), params->time);
    glUniform1i(p.Loc("uFrame"), (GLint)mFrame);
    glUniform1i(p.Loc("uDebugView"), params->settings.debugView);
    glUniformMatrix4fv(p.Loc("uLightViewProj"), kCascades, GL_FALSE, &mLightViewProj[0][0]);
    float lightLen = std::sqrt(params->lightDir[0] * params->lightDir[0] + params->lightDir[1] * params->lightDir[1] +
                               params->lightDir[2] * params->lightDir[2]);
    lightLen = std::max(lightLen, 1e-6f);
    glUniform3f(p.Loc("uLightDir"), params->lightDir[0] / lightLen, params->lightDir[1] / lightLen,
                params->lightDir[2] / lightLen);
    glUniform3fv(p.Loc("uLightColor"), 1, params->lightColor);
    glUniform3fv(p.Loc("uAmbientColor"), 1, params->ambientColor);
    glUniform1f(p.Loc("uHasSun"), params->hasSun ? 1.0f : 0.0f);
    glUniform1f(p.Loc("uShadowSoftness"), params->settings.shadowSoftness);
    glUniform1fv(p.Loc("uShadowTexel"), kCascades, mShadowTexelWorld);
    glUniform1f(p.Loc("uShadowsValid"), mShadowsValid ? 1.0f : 0.0f);
    glUniformMatrix4fv(p.Loc("uSkyViewProj"), 2, GL_FALSE, &mSkyViewProj[0][0]);
    glUniform1f(p.Loc("uRainMapValid"), mRainMapValid ? 1.0f : 0.0f);
    glUniform3fv(p.Loc("uLightningDir"), 1, params->lightningDir);
    glUniform1f(p.Loc("uLightningFlash"), mLightningMapValid ? params->lightningFlash : 0.0f);

    glUniform1i(p.Loc("uSceneColor"), kUnitScene);
    glUniform1i(p.Loc("uSource"), kUnitScene);
    glUniform1i(p.Loc("uSceneDepth"), kUnitDepth);
    glUniform1i(p.Loc("uShadowMap"), kUnitShadowMap);
    glUniform1i(p.Loc("uOpaqueDepth"), kUnitAux0);
    glUniform1i(p.Loc("uAoTex"), kUnitAux0);
    glUniform1i(p.Loc("uShadowTex"), kUnitAux1);
    glUniform1i(p.Loc("uBloom"), kUnitBloom);
    glUniform1i(p.Loc("uShadowRaw"), kUnitShadowRaw);
    glUniform1i(p.Loc("uPointShadowMap"), kUnitPointShadowMap);
    glUniform1i(p.Loc("uPointTex"), kUnitAux2);
    glUniform1i(p.Loc("uSkyMap"), kUnitSkyMap);
    glUniform1i(p.Loc("uFogTex"), kUnitAux2);
}

void PostFxOGL::BindTexture(int unit, GLuint texture) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, texture);
}

void PostFxOGL::DrawFullscreen(GLuint fbo, int width, int height) {
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glViewport(0, 0, width, height);
    glBindVertexArray(mVao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

void PostFxOGL::RunOpaqueStage(const FramebufferOGL& target, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;

    bool sunShadows = (s.shadows || s.godRays) && frame.params->hasSun;
    bool pointLightsOn = s.pointLights && frame.numPointLights > 0;
    bool pointShadows = pointLightsOn && s.pointShadows &&
                        std::any_of(frame.pointLights, frame.pointLights + frame.numPointLights,
                                    [](const PostFxPointLight& l) { return l.castsShadow != 0; });
    bool rainMap = s.wetSurfaces && frame.params->wetness > 0.0f;
    bool lightning = s.lightning && frame.params->lightningFlash > 0.0f;
    if (sunShadows || pointShadows || rainMap || lightning) {
        UploadCasters(frame);
    }
    EnsureSkyMap();
    if (rainMap || lightning) {
        RenderSkyMaps(frame, rainMap, lightning);
    } else {
        mRainMapValid = false;
        mLightningMapValid = false;
    }
    if (sunShadows) {
        RenderShadowMap(frame);
    } else {
        mShadowsValid = false;
    }
    if (pointShadows) {
        RenderPointShadowMaps(frame);
    } else {
        std::fill(std::begin(mPointShadowSlot), std::end(mPointShadowSlot), -1);
    }

    bool debugOpaque = (s.debugView >= POSTFX_DEBUG_SHADOW && s.debugView <= POSTFX_DEBUG_WORLD_POS) ||
                       s.debugView == POSTFX_DEBUG_POINT_LIGHTS;
    bool shadowsOn = s.shadows && mShadowsValid;
    bool lighting = shadowsOn || s.ssao || s.bounceLight || pointLightsOn || mLightningMapValid || debugOpaque;
    // The world stage reads the opaque depth for reflections, wet surfaces and god rays
    bool worldUsesOpaque = s.water || (s.godRays && frame.params->hasSun) || rainMap ||
                           s.debugView == POSTFX_DEBUG_WATER || s.debugView == POSTFX_DEBUG_WETNESS;
    if (lighting || worldUsesOpaque) {
        CaptureScene(target, mOpaqueScene);
    }
    if (!lighting) {
        return;
    }

    BindTexture(kUnitScene, mOpaqueScene.color.id);
    BindTexture(kUnitDepth, mOpaqueScene.depth.id);
    BindTexture(kUnitShadowMap, mShadowMap.id);
    BindTexture(kUnitPointShadowMap, mPointShadowMap.id);
    BindTexture(kUnitSkyMap, mSkyMap.id);

    UseProgram(mLightingProgram, frame);
    SetPointLightUniforms(mLightingProgram, frame);
    glUniform1f(mLightingProgram.Loc("uShadowsOn"), shadowsOn ? 1.0f : 0.0f);
    glUniform1f(mLightingProgram.Loc("uAoOn"), s.ssao ? 1.0f : 0.0f);
    glUniform1f(mLightingProgram.Loc("uBounceOn"), s.bounceLight ? 1.0f : 0.0f);
    glUniform1f(mLightingProgram.Loc("uAoRadius"), s.aoRadius);
    DrawFullscreen(mLighting.fbo, mLighting.color.width, mLighting.color.height);

    BindTexture(kUnitAux0, mLighting.color.id);
    BindTexture(kUnitAux1, mLighting.color2.id);
    BindTexture(kUnitAux2, mLighting.color3.id);
    UseProgram(mOpaqueCompositeProgram, frame);
    glUniform1f(mOpaqueCompositeProgram.Loc("uPointStrength"), pointLightsOn ? s.pointLightStrength : 0.0f);
    glUniform1f(mOpaqueCompositeProgram.Loc("uShadowStrength"), shadowsOn ? s.shadowStrength : 0.0f);
    glUniform1f(mOpaqueCompositeProgram.Loc("uAoStrength"), s.ssao ? s.aoStrength : 0.0f);
    glUniform1f(mOpaqueCompositeProgram.Loc("uBounceStrength"), s.bounceLight ? s.bounceStrength : 0.0f);
    glUniform1f(mOpaqueCompositeProgram.Loc("uLightningStrength"), s.lightningStrength);
    DrawFullscreen(target.fbo, target.width, target.height);
}

GLuint PostFxOGL::RunBloom(GLuint source, const PostFxSettings& settings) {
    BindTexture(kUnitScene, source);
    glUseProgram(mBloomPrefilterProgram.id);
    glUniform1i(mBloomPrefilterProgram.Loc("uSource"), kUnitScene);
    glUniform1f(mBloomPrefilterProgram.Loc("uThreshold"), settings.bloomThreshold);
    DrawFullscreen(mBloomChain[0].fbo, mBloomChain[0].color.width, mBloomChain[0].color.height);

    glUseProgram(mBloomDownProgram.id);
    glUniform1i(mBloomDownProgram.Loc("uSource"), kUnitScene);
    for (size_t i = 1; i < mBloomChain.size(); i++) {
        BindTexture(kUnitScene, mBloomChain[i - 1].color.id);
        DrawFullscreen(mBloomChain[i].fbo, mBloomChain[i].color.width, mBloomChain[i].color.height);
    }

    // Additive upsample back up the chain
    glUseProgram(mBloomUpProgram.id);
    glUniform1i(mBloomUpProgram.Loc("uSource"), kUnitScene);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    for (size_t i = mBloomChain.size() - 1; i > 0; i--) {
        BindTexture(kUnitScene, mBloomChain[i].color.id);
        DrawFullscreen(mBloomChain[i - 1].fbo, mBloomChain[i - 1].color.width, mBloomChain[i - 1].color.height);
    }
    glDisable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    return mBloomChain[0].color.id;
}

// Mist, and the glow of local lights in it, at half resolution into mFog
void PostFxOGL::RunFog(const PostFxFrame& frame, float mist, float haze) {
    const PostFxSettings& s = frame.params->settings;
    BindTexture(kUnitDepth, mWorldScene.depth.id);
    BindTexture(kUnitShadowMap, mShadowMap.id);
    UseProgram(mFogProgram, frame);
    SetPointLightUniforms(mFogProgram, frame);
    glUniform1f(mFogProgram.Loc("uMist"), mist);
    glUniform1f(mFogProgram.Loc("uMistGroundY"), frame.params->mistGroundY);
    glUniform1f(mFogProgram.Loc("uMistHeight"), std::max(s.mistHeight, 1.0f));
    glUniform1f(mFogProgram.Loc("uHaze"), haze);
    DrawFullscreen(mFog.fbo, mFog.color.width, mFog.color.height);
}

void PostFxOGL::RunWorldStage(const FramebufferOGL& target, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    bool debugWorld = s.debugView == POSTFX_DEBUG_WATER || s.debugView == POSTFX_DEBUG_SHADOW_MAP;
    bool godRays = s.godRays && mShadowsValid && frame.params->hasSun;
    bool wet = s.wetSurfaces && frame.params->wetness > 0.0f;
    bool debugWet = s.debugView == POSTFX_DEBUG_WETNESS;
    // Mist too faint to notice is skipped. Halos alone are cheap enough to draw at full resolution in the world pass.
    float mist = s.groundMist ? frame.params->mist * s.mistDensity : 0.0f;
    bool fog = mist > 0.05f || s.debugView == POSTFX_DEBUG_FOG;
    float haze = s.lightHalos && s.pointLights && frame.numPointLights > 0 ? frame.params->haze * s.haloStrength : 0.0f;
    bool halos = haze > 0.01f;
    if (!s.water && !godRays && !wet && !fog && !halos && !s.depthOfField && !s.bloom && !s.grading && !s.vignette &&
        !debugWorld && !debugWet) {
        return;
    }

    CaptureScene(target, mWorldScene);
    if (fog) {
        RunFog(frame, mist, haze);
    }
    GLuint current = mWorldScene.color.id;
    Target* next = &mPingA;
    auto swapPing = [&]() {
        current = next->color.id;
        next = next == &mPingA ? &mPingB : &mPingA;
    };

    BindTexture(kUnitShadowMap, mShadowMap.id);
    BindTexture(kUnitSkyMap, mSkyMap.id);

    if (s.water || godRays || wet || fog || halos || s.debugView == POSTFX_DEBUG_WATER || debugWet) {
        BindTexture(kUnitScene, current);
        BindTexture(kUnitDepth, mWorldScene.depth.id);
        BindTexture(kUnitAux0, mOpaqueScene.depth.id);
        BindTexture(kUnitAux2, mFog.color.id);
        UseProgram(mWorldProgram, frame);
        glUniform1f(mWorldProgram.Loc("uWaterOn"), s.water || s.debugView == POSTFX_DEBUG_WATER ? 1.0f : 0.0f);
        glUniform1f(mWorldProgram.Loc("uGodRaysOn"), godRays ? 1.0f : 0.0f);
        glUniform1f(mWorldProgram.Loc("uWaterReflectivity"), s.waterReflectivity);
        glUniform1f(mWorldProgram.Loc("uWaterWaves"), s.waterWaves);
        glUniform1f(mWorldProgram.Loc("uGodRayStrength"), s.godRayStrength);
        glUniform1f(mWorldProgram.Loc("uShadowDistance"), s.shadowDistance);
        glUniform1f(mWorldProgram.Loc("uWetOn"), wet || debugWet ? 1.0f : 0.0f);
        glUniform1f(mWorldProgram.Loc("uFogOn"), fog ? 1.0f : 0.0f);
        glUniform1f(mWorldProgram.Loc("uInlineHaze"), halos && !fog ? haze : 0.0f);
        if (halos && !fog) {
            SetPointLightUniforms(mWorldProgram, frame);
        }
        glUniform1f(mWorldProgram.Loc("uWetness"), s.wetSurfaces ? frame.params->wetness : 0.0f);
        glUniform1f(mWorldProgram.Loc("uRain"), frame.params->rain);
        glUniform1f(mWorldProgram.Loc("uPuddleAmount"), s.puddleAmount);

        int numWater = std::clamp(frame.params->numWaterPlanes, 0, POSTFX_MAX_WATER_PLANES);
        float rects[POSTFX_MAX_WATER_PLANES * 4];
        float heights[POSTFX_MAX_WATER_PLANES];
        for (int i = 0; i < numWater; i++) {
            const PostFxWaterPlane& w = frame.params->waterPlanes[i];
            rects[i * 4 + 0] = w.minX;
            rects[i * 4 + 1] = w.minZ;
            rects[i * 4 + 2] = w.maxX;
            rects[i * 4 + 3] = w.maxZ;
            heights[i] = w.y;
        }
        glUniform1i(mWorldProgram.Loc("uNumWater"), numWater);
        if (numWater > 0) {
            glUniform4fv(mWorldProgram.Loc("uWaterRect"), numWater, rects);
            glUniform1fv(mWorldProgram.Loc("uWaterY"), numWater, heights);
        }
        DrawFullscreen(next->fbo, mWidth, mHeight);
        swapPing();
    }

    if (s.depthOfField) {
        float heightScale = (float)frame.viewport[3] / 1080.0f;
        BindTexture(kUnitScene, current);
        BindTexture(kUnitDepth, mWorldScene.depth.id);
        UseProgram(mDofProgram, frame);
        glUniform1f(mDofProgram.Loc("uFocusDistance"), frame.params->focusDistance);
        glUniform1f(mDofProgram.Loc("uFocusRange"), s.dofFocusRange);
        glUniform1f(mDofProgram.Loc("uMaxRadius"), s.dofStrength * heightScale);
        DrawFullscreen(next->fbo, mWidth, mHeight);
        swapPing();
    }

    GLuint bloom = 0;
    if (s.bloom) {
        bloom = RunBloom(current, s);
    }

    BindTexture(kUnitScene, current);
    BindTexture(kUnitBloom, bloom);
    bool rawShadow = s.debugView == POSTFX_DEBUG_SHADOW_MAP;
    if (rawShadow) {
        BindTexture(kUnitShadowRaw, mShadowMap.id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);
        BindTexture(kUnitShadowMap, 0);
    }
    UseProgram(mFinalProgram, frame);
    glUniform1f(mFinalProgram.Loc("uBloomOn"), s.bloom ? 1.0f : 0.0f);
    glUniform1f(mFinalProgram.Loc("uBloomStrength"), s.bloomStrength);
    glUniform1f(mFinalProgram.Loc("uGradingOn"), s.grading ? 1.0f : 0.0f);
    glUniform1f(mFinalProgram.Loc("uExposure"), s.exposure);
    glUniform1f(mFinalProgram.Loc("uContrast"), s.contrast);
    glUniform1f(mFinalProgram.Loc("uSaturation"), s.saturation);
    glUniform1f(mFinalProgram.Loc("uWarmth"), s.warmth);
    glUniform1f(mFinalProgram.Loc("uVignetteOn"), s.vignette ? 1.0f : 0.0f);
    glUniform1f(mFinalProgram.Loc("uVignetteStrength"), s.vignetteStrength);
    DrawFullscreen(target.fbo, target.width, target.height);

    if (rawShadow) {
        BindTexture(kUnitShadowRaw, mShadowMap.id);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    }
}

// Timer queries and BGRA readback are desktop GL only
#ifndef USE_OPENGLES
// Dev aid: GPU time per stage, logged as a running average while capturing
void PostFxOGL::BeginTiming(int stage) {
    StageTimer& t = mTimers[stage == POSTFX_STAGE_OPAQUE_END ? 0 : 1];
    if (t.query == 0) {
        glGenQueries(1, &t.query);
    }
    if (t.pending) {
        GLuint64 ns = 0;
        glGetQueryObjectui64v(t.query, GL_QUERY_RESULT, &ns);
        t.totalMs += ns / 1.0e6;
        t.samples++;
        t.pending = false;
    }
    glBeginQuery(GL_TIME_ELAPSED, t.query);
}

void PostFxOGL::EndTiming(int stage) {
    StageTimer& t = mTimers[stage == POSTFX_STAGE_OPAQUE_END ? 0 : 1];
    glEndQuery(GL_TIME_ELAPSED);
    t.pending = true;
    if (stage == POSTFX_STAGE_WORLD_END && mTimers[0].samples >= 120) {
        SPDLOG_INFO("PostFx: opaque stage {:.2f} ms, world stage {:.2f} ms (GPU avg over {} frames)",
                    mTimers[0].totalMs / mTimers[0].samples, mTimers[1].totalMs / std::max(mTimers[1].samples, 1),
                    mTimers[0].samples);
        for (StageTimer& timer : mTimers) {
            timer.totalMs = 0.0;
            timer.samples = 0;
        }
    }
}

// Dev aid: LUS_POSTFX_CAPTURE_DIR=<dir> writes the finished world image as a TGA every few seconds
void PostFxOGL::DumpCapture(const FramebufferOGL& target) {
    const char* dir = std::getenv("LUS_POSTFX_CAPTURE_DIR");
    if (dir == nullptr || (mFrame % 120) != 0) {
        return;
    }
    CaptureScene(target, mWorldScene);
    int w = mWorldScene.color.width, h = mWorldScene.color.height;
    std::vector<uint8_t> pixels((size_t)w * h * 4);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, mWorldScene.fbo);
    glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());

    uint8_t header[18] = {};
    header[2] = 2; // Uncompressed true-color
    header[12] = w & 0xFF;
    header[13] = (w >> 8) & 0xFF;
    header[14] = h & 0xFF;
    header[15] = (h >> 8) & 0xFF;
    header[16] = 32;
    header[17] = 8;
    std::string path = std::string(dir) + "/capture_" + std::to_string(mFrame / 120) + ".tga";
    std::ofstream file(path, std::ios::binary);
    file.write((const char*)header, sizeof(header));
    file.write((const char*)pixels.data(), pixels.size());
}
#else
void PostFxOGL::BeginTiming(int stage) {
}

void PostFxOGL::EndTiming(int stage) {
}

void PostFxOGL::DumpCapture(const FramebufferOGL& target) {
}
#endif

void PostFxOGL::Apply(const FramebufferOGL& target, const PostFxFrame& frame) {
    if (frame.params == nullptr) {
        return;
    }

    // Drop errors raised earlier in the frame so the check below only reports our own
    while (glGetError() != GL_NO_ERROR) {}

    SavedState saved = SaveState();
    bool profiling = std::getenv("LUS_POSTFX_CAPTURE_DIR") != nullptr;
    if (profiling) {
        BeginTiming(frame.stage);
    }

    EnsurePrograms();
    EnsureResources((int)target.width, (int)target.height, frame.params->settings.shadowMapSize);

    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_POLYGON_OFFSET_FILL);
    glDepthMask(GL_FALSE);

    if (frame.stage == POSTFX_STAGE_OPAQUE_END) {
        mFrame++;
        RunOpaqueStage(target, frame);
    } else if (frame.stage == POSTFX_STAGE_WORLD_END) {
        RunWorldStage(target, frame);
        DumpCapture(target);
        if (profiling && (mFrame % 120) == 0) {
            const float* l = frame.params->lightDir;
            SPDLOG_INFO("PostFx: light dir ({:.2f}, {:.2f}, {:.2f}) eye ({:.0f}, {:.0f}, {:.0f}) casters {} water {}",
                        l[0], l[1], l[2], frame.eye[0], frame.eye[1], frame.eye[2], frame.casterVertCount / 3,
                        frame.params->numWaterPlanes);
            SPDLOG_INFO("PostFx: cutout batches {}", frame.cutoutBatchCount);
        }
    }

    if (profiling) {
        EndTiming(frame.stage);
    }

    GLenum err = glGetError();
    if (err != GL_NO_ERROR) {
        static int reported = 0;
        if (reported++ < 10) {
            SPDLOG_ERROR("PostFx: GL error 0x{:x} in stage {}", err, frame.stage);
        }
    }

    RestoreState(saved);
}

} // namespace Fast
#endif
