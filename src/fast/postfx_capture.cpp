#include "fast/postfx_capture.h"

#include <algorithm>
#include <cmath>

namespace Fast {

namespace {

// Casters are drawn object by object, so a short run of triangles stays close together and culls well as one
constexpr size_t kCasterChunkVerts = 192 * 3;

PostFxBounds EmptyBounds() {
    return { { 1e30f, 1e30f, 1e30f }, { -1e30f, -1e30f, -1e30f } };
}

void Grow(PostFxBounds& bounds, const float v[3]) {
    for (int j = 0; j < 3; j++) {
        bounds.min[j] = std::min(bounds.min[j], v[j]);
        bounds.max[j] = std::max(bounds.max[j], v[j]);
    }
}

float Lerp(float a, float b, float t) {
    return a + t * (b - a);
}

bool InvertMatrix(const float in[4][4], float out[4][4]) {
    double m[16], inv[16];
    for (int i = 0; i < 16; i++) {
        m[i] = in[i / 4][i % 4];
    }

    inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] +
             m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] -
             m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] +
             m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] -
              m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] -
             m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] +
             m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] -
             m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] +
              m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] +
             m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] -
             m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] +
              m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] -
              m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] -
             m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] +
             m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] -
              m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] -
              m[8] * m[2] * m[5];

    double det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
    if (det == 0.0) {
        return false;
    }
    for (int i = 0; i < 16; i++) {
        out[i / 4][i % 4] = (float)(inv[i] / det);
    }
    return true;
}

} // namespace

bool PostFxSetView(PostFxFrame& frame, const float viewProj[4][4]) {
    std::copy(&viewProj[0][0], &viewProj[0][0] + 16, &frame.viewProj[0][0]);
    if (!InvertMatrix(viewProj, frame.clipToWorld) || frame.clipToWorld[2][3] == 0.0f) {
        return false;
    }
    // The eye is the world point that projects to w = 0 at the screen center
    for (int i = 0; i < 3; i++) {
        frame.eye[i] = frame.clipToWorld[2][i] / frame.clipToWorld[2][3];
    }
    return true;
}

void PostFxInterpolatePointLights(PostFxFrame& frame, const PostFxParams& params, float t) {
    frame.numPointLights = std::clamp(params.numPointLights, 0, POSTFX_MAX_POINT_LIGHTS);
    for (int i = 0; i < frame.numPointLights; i++) {
        PostFxPointLight light = params.pointLights[i];
        for (int j = 0; j < 3; j++) {
            light.pos[j] = Lerp(light.prevPos[j], light.pos[j], t);
            light.color[j] = Lerp(light.prevColor[j], light.color[j], t);
        }
        light.radius = Lerp(light.prevRadius, light.radius, t);
        frame.pointLights[i] = light;
    }
}

void PostFxInterpolateBeams(PostFxFrame& frame, const PostFxParams& params, float t) {
    frame.numBeams = std::clamp(params.sky.numBeams, 0, POSTFX_MAX_BEAMS);
    for (int i = 0; i < frame.numBeams; i++) {
        PostFxBeam beam = params.sky.beams[i];
        float len2 = 0.0f;
        for (int j = 0; j < 3; j++) {
            beam.origin[j] = Lerp(beam.prevOrigin[j], beam.origin[j], t);
            beam.dir[j] = Lerp(beam.prevDir[j], beam.dir[j], t);
            len2 += beam.dir[j] * beam.dir[j];
        }
        // Directions a turn apart blend through the middle, which is shorter than a unit vector
        float scale = len2 > 1e-6f ? 1.0f / std::sqrt(len2) : 0.0f;
        for (float& d : beam.dir) {
            d *= scale;
        }
        frame.beams[i] = beam;
    }
}

void PostFxCapture::CasterList::Clear() {
    verts.clear();
    chunks.clear();
}

void PostFxCapture::CasterList::Add(const float v1[3], const float v2[3], const float v3[3]) {
    if (chunks.empty() || chunks.back().vertCount >= kCasterChunkVerts) {
        chunks.push_back({ verts.size() / 3, 0, EmptyBounds() });
    }
    PostFxCasterChunk& chunk = chunks.back();
    size_t at = verts.size();
    verts.resize(at + 9);
    for (const float* v : { v1, v2, v3 }) {
        std::copy(v, v + 3, verts.data() + at);
        at += 3;
        Grow(chunk.bounds, v);
    }
    chunk.vertCount += 3;
}

void PostFxCapture::CasterList::Append(const CasterList& other) {
    size_t firstVert = verts.size() / 3;
    verts.insert(verts.end(), other.verts.begin(), other.verts.end());
    for (PostFxCasterChunk chunk : other.chunks) {
        chunk.firstVert += firstVert;
        chunks.push_back(chunk);
    }
}

void PostFxCapture::GroundList::Clear() {
    verts.clear();
    batches.clear();
}

void PostFxCapture::ResetFrame() {
    mCapturingCasters = false;
    mCapturingGround = false;
    mFindingWater = false;
    mOpaqueWorld = false;
    mNormalMaps = false;
    mSpecularMaps = false;
    mParallax = false;
    mBillboardMtx = nullptr;
    mBillboardMtxBytes = 0;
}

void PostFxCapture::BeginWorld(const PostFxParams& params, PostFxCaps caps, const float eye[3]) {
    mCasters.Clear();
    mBillboardCasters.Clear();
    mPointCasterChunkCount = 0;
    mCutoutVerts.clear();
    mCutoutBatches.clear();
    mSortedCutoutVerts.clear();
    mSortedCutoutBatches.clear();

    mBillboardMtx = (const uint8_t*)params.billboardMtx;
    mBillboardMtxBytes = params.billboardMtx != nullptr ? params.billboardMtxBytes : 0;
    std::copy(eye, eye + 3, mEye);

    mGround.Clear();
    mWalls.Clear();
    mCapturingGround = caps.effects && caps.gbuffer && PostFxWantsPlants(params);
    mFindingWater = caps.effects && PostFxWantsWater(params);
    mGroundMtx = params.groundMtx;
    // The map the ground is drawn into reaches a little past the plants; 0 where none grow there
    mGroundReach = PostFxGroundMapHalfSize(params.settings);
    mIceGroundReach = PostFxIceGroundReach(params.settings);
    mGroundCenter = PostFxGroundMapCenter(eye, mGroundReach);
    mWallReach = PostFxWallReach(params.settings);
    mPlacedPlants = PostFxPlacedPlantsGrown(params.settings);
    mActorPlants = PostFxActorPlantsGrown(params.settings);

    const PostFxSettings& s = params.settings;
    mCapturingCasters = caps.effects && PostFxWantsCasters(params);
    mSurfaceNormals = caps.effects && caps.gbuffer && PostFxWantsSurfaceNormals(params);
    bool materialMaps = caps.effects && caps.gbuffer && PostFxWantsMaterialMaps(s);
    mNormalMaps = materialMaps && s.normalMaps;
    mSpecularMaps = materialMaps && s.specularMaps;
    mParallax = mNormalMaps && s.parallax && s.parallaxDepth > 0.0f;
    mOpaqueWorld = true;

    mFramesWithoutMaterialMaps =
        mMaterialMapsDrawn ? 0 : std::min(mFramesWithoutMaterialMaps + 1, kMaterialMapLingerFrames);
    mMaterialMapsDrawn = false;
    mSpecularMapsDrawn = false;
}

void PostFxCapture::EndOpaque() {
    mOpaqueWorld = false;
    if (!mCapturingCasters) {
        return;
    }
    mCapturingCasters = false;
    mPointCasterChunkCount = mCasters.chunks.size();
    mCasters.Append(mBillboardCasters);
    SortCutoutsByTexture();
}

void PostFxCapture::EndWorld() {
    mCapturingGround = false;
    mFindingWater = false;
}

namespace {

// Measured across the ground. Nothing is in a reach of 0.
bool TriangleInReach(const float v1[3], const float v2[3], const float v3[3], const float center[3], float reach) {
    if (reach <= 0.0f) {
        return false;
    }
    float minX = std::min({ v1[0], v2[0], v3[0] }), maxX = std::max({ v1[0], v2[0], v3[0] });
    float minZ = std::min({ v1[2], v2[2], v3[2] }), maxZ = std::max({ v1[2], v2[2], v3[2] });
    return PostFxDistanceSqXZ(minX, minZ, maxX, maxZ, center) <= reach * reach;
}

} // namespace

// From the ground map's center, so what is kept only changes as the map moves
bool PostFxCapture::GroundInReach(const float v1[3], const float v2[3], const float v3[3]) const {
    return TriangleInReach(v1, v2, v3, mGroundCenter.data(), mGroundReach);
}

bool PostFxCapture::IceGroundInReach(const float v1[3], const float v2[3], const float v3[3]) const {
    return mIceGroundReach > mGroundReach && TriangleInReach(v1, v2, v3, mGroundCenter.data(), mIceGroundReach);
}

bool PostFxCapture::WallInReach(const float v1[3], const float v2[3], const float v3[3]) const {
    return TriangleInReach(v1, v2, v3, mEye, mWallReach);
}

void PostFxCapture::AddGround(const PostFxGroundMaterial& material, const PostFxGroundVertex tri[3]) {
    mGround.Add(material, tri);
}

void PostFxCapture::AddWall(const PostFxGroundMaterial& material, const PostFxGroundVertex tri[3]) {
    mWalls.Add(material, tri);
}

void PostFxCapture::GroundList::Add(const PostFxGroundMaterial& material, const PostFxGroundVertex tri[3]) {
    if (batches.empty() || !(batches.back().material == material)) {
        batches.push_back({ material, verts.size() / kPostFxGroundVertexFloats, 0 });
    }
    size_t at = verts.size();
    verts.resize(at + 3 * kPostFxGroundVertexFloats);
    float* out = verts.data() + at;
    for (int i = 0; i < 3; i++) {
        const PostFxGroundVertex& v = tri[i];
        const float packed[kPostFxGroundVertexFloats] = { v.world[0], v.world[1], v.world[2], v.uv[0][0], v.uv[0][1],
                                                          v.uv[1][0], v.uv[1][1], v.shade[0], v.shade[1], v.shade[2] };
        out = std::copy(packed, packed + kPostFxGroundVertexFloats, out);
    }
    batches.back().vertCount += 3;
}

void PostFxCapture::AddCaster(const float v1[3], const float v2[3], const float v3[3], bool billboard) {
    (billboard ? mBillboardCasters : mCasters).Add(v1, v2, v3);
}

void PostFxCapture::AddCutout(uint32_t textureId, bool billboard, const PostFxCutoutVertex tri[3]) {
    if (mCutoutBatches.empty() || mCutoutBatches.back().textureId != textureId ||
        mCutoutBatches.back().billboard != billboard || mCutoutBatches.back().vertCount >= kCasterChunkVerts) {
        mCutoutBatches.push_back(
            { textureId, billboard, mCutoutVerts.size() / kPostFxCutoutVertexFloats, 0, EmptyBounds() });
    }
    PostFxCutoutBatch& batch = mCutoutBatches.back();
    size_t at = mCutoutVerts.size();
    mCutoutVerts.resize(at + 3 * kPostFxCutoutVertexFloats);
    float* out = mCutoutVerts.data() + at;
    for (int i = 0; i < 3; i++) {
        const PostFxCutoutVertex& v = tri[i];
        const float packed[kPostFxCutoutVertexFloats] = { v.world[0], v.world[1], v.world[2], v.u,
                                                          v.v,        v.clampU,   v.clampV };
        out = std::copy(packed, packed + kPostFxCutoutVertexFloats, out);
        Grow(batch.bounds, v.world);
    }
    batch.vertCount += 3;
}

// Batches arrive in draw order, where one texture can come up many times. Grouping them by texture lets a shadow pass
// draw each texture's visible batches with few draw calls.
void PostFxCapture::SortCutoutsByTexture() {
    // Keyed by texture, then draw order, so an in-place sort keeps each texture's batches in the order they came
    mCutoutOrder.clear();
    for (size_t i = 0; i < mCutoutBatches.size(); i++) {
        mCutoutOrder.emplace_back(mCutoutBatches[i].textureId, i);
    }
    std::sort(mCutoutOrder.begin(), mCutoutOrder.end());

    mSortedCutoutVerts.reserve(mCutoutVerts.size());
    mSortedCutoutBatches.reserve(mCutoutBatches.size());
    for (const auto& [textureId, index] : mCutoutOrder) {
        PostFxCutoutBatch batch = mCutoutBatches[index];
        auto first = mCutoutVerts.begin() + batch.firstVert * kPostFxCutoutVertexFloats;
        batch.firstVert = mSortedCutoutVerts.size() / kPostFxCutoutVertexFloats;
        mSortedCutoutVerts.insert(mSortedCutoutVerts.end(), first, first + batch.vertCount * kPostFxCutoutVertexFloats);
        mSortedCutoutBatches.push_back(batch);
    }
}

void PostFxCapture::NoteMaterialMapDrawn(bool specular) {
    mMaterialMapsDrawn = true;
    mSpecularMapsDrawn |= specular;
}

void PostFxCapture::FillFrame(PostFxFrame& frame) const {
    frame.casterTris = mCasters.verts.data();
    frame.casterVertCount = mCasters.verts.size() / 3;
    frame.casterChunks = mCasters.chunks.data();
    frame.casterChunkCount = mCasters.chunks.size();
    frame.pointCasterChunkCount = std::min(mPointCasterChunkCount, frame.casterChunkCount);
    frame.cutoutVerts = mSortedCutoutVerts.data();
    frame.cutoutVertCount = mSortedCutoutVerts.size() / kPostFxCutoutVertexFloats;
    frame.cutoutBatches = mSortedCutoutBatches.data();
    frame.cutoutBatchCount = mSortedCutoutBatches.size();
    frame.groundVerts = mGround.verts.data();
    frame.groundVertCount = mGround.verts.size() / kPostFxGroundVertexFloats;
    frame.groundBatches = mGround.batches.data();
    frame.groundBatchCount = mGround.batches.size();
    frame.wallVerts = mWalls.verts.data();
    frame.wallVertCount = mWalls.verts.size() / kPostFxGroundVertexFloats;
    frame.wallBatches = mWalls.batches.data();
    frame.wallBatchCount = mWalls.batches.size();
    frame.surfaceNormals = mSurfaceNormals;
    frame.materialMaps = mMaterialMapsDrawn;
    frame.specularMaps = mSpecularMapsDrawn;
}

} // namespace Fast
