#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_plants.h"

#include <algorithm>
#include <string>

namespace Fast {

namespace {

// Two cards, each a strip of two rows with its ends repeated
constexpr int kFlowerVerts = 16;

} // namespace

// The flowers' layout, with that of the plants on walls they are placed as
const char* FlowerShaderDefines() {
    static const std::string defines = std::string(WallShaderDefines()) + "#define FLOWER_VERTS " +
                                       std::to_string(kFlowerVerts) + "\n#define FIRST_FLOWER_KIND " +
                                       std::to_string(kPostFxFirstFlowerKind) + "\n";
    return defines.c_str();
}

// Flowers grow on ground whose growth maps paint them, once their images have loaded
bool PostFxOGL::WantsFlowers(const PostFxFrame& frame) const {
    return PostFxWantsFlowers(frame.params->settings) && frame.flowers != nullptr && frame.groundVertCount > 0 &&
           std::any_of(frame.groundBatches, frame.groundBatches + frame.groundBatchCount,
                       [](const PostFxGroundBatch& b) { return (b.material.placedPlants & kPostFxFlowers) != 0; });
}

// The flowers on the ground within the grass's reach that show in the camera's view. WantsFlowers said they grow.
void PostFxOGL::DrawFlowers(const FramebufferOGL& target, const PostFxFrame& frame) {
    if (!Ready(mFlowerProgram)) {
        return;
    }
    const PlacedPlant plant = FlowerPlant(frame.params->settings);
    GatherFlowerGround(frame);
    mFlowers.clumps.clear();
    mFlowers.draws.clear();
    FindPlantInstances(mFlowerBatches.data(), mFlowerBatches.size(), plant.flag, mFlowers,
                       [&](int tri) { AddClumps(frame, mFlowerVerts.data(), tri, plant, mFlowers); });
    if (mFlowers.clumps.empty()) {
        return;
    }
    EnsurePlantBuffers();
    UpdateFlowerAtlas(*frame.flowers);
    UploadTriangles(mFlowerTris, mFlowerVerts.data(), mFlowerVerts.size() / kPostFxGroundVertexFloats);
    BeginPlantPass(target, frame);
    BindTexture(kUnitPlantTris, mFlowerTris.texture.id);
    BindTexture(kUnitFlowers, mFlowerAtlas.id);
    glBindVertexArray(mPlantVao);
    glBindBuffer(GL_ARRAY_BUFFER, mPlantClumpVbo);
    SetPlantUniforms(mFlowerProgram, frame, plant.reach);
    SetFlowerUniforms(mFlowerProgram, frame);
    SetSurfaceLightUniforms(mFlowerProgram, frame);
    DrawPlantInstances(mFlowerProgram, mFlowerBatches.data(), mFlowers, kFlowerVerts, kGrassClumpsPerInstance, false);
}

// The ground batches whose growth maps grow flowers, their triangles gathered on their own: the rest of the ground
// isn't uploaded for them
void PostFxOGL::GatherFlowerGround(const PostFxFrame& frame) {
    mFlowerBatches.clear();
    mFlowerVerts.clear();
    for (size_t b = 0; b < frame.groundBatchCount; b++) {
        const PostFxGroundBatch& batch = frame.groundBatches[b];
        if ((batch.material.placedPlants & kPostFxFlowers) == 0) {
            continue;
        }
        const float* first = frame.groundVerts + batch.firstVert * kPostFxGroundVertexFloats;
        mFlowerBatches.push_back({ batch.material, mFlowerVerts.size() / kPostFxGroundVertexFloats, batch.vertCount });
        mFlowerVerts.insert(mFlowerVerts.end(), first, first + batch.vertCount * kPostFxGroundVertexFloats);
    }
}

// A flower to about every spacing's square of a triangle, as far off as the grass reaches, standing up to the largest
// size above it
PostFxOGL::PlacedPlant PostFxOGL::FlowerPlant(const PostFxSettings& s) {
    const float spacing = std::max(s.flowerSpacing, 1.0f);
    return { kPostFxFlowers, spacing * spacing, s.grassDistance, s.flowerSize * 1.25f, true };
}

void PostFxOGL::SetFlowerUniforms(Program& p, const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    const PostFxFlowerAtlas& atlas = *frame.flowers;
    glUniform1i(p.Loc("uFlowerCount"), atlas.count);
    glUniform1f(p.Loc("uFlowerSize"), s.flowerSize);
    glUniform1f(p.Loc("uFlowerAspect"), (float)atlas.width / (float)(atlas.count * atlas.height));
    glUniform1f(p.Loc("uWind"), s.grassWind);
}

// Uploaded again only when the images change, with mip levels: flowers are seen from near and far
void PostFxOGL::UpdateFlowerAtlas(const PostFxFlowerAtlas& atlas) {
    if (mFlowerAtlas.id != 0 && mFlowerAtlasVersion == atlas.version) {
        return;
    }
    if (mFlowerAtlas.id == 0) {
        glGenTextures(1, &mFlowerAtlas.id);
    }
    BindTexture(kUnitFlowers, mFlowerAtlas.id);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, (GLsizei)atlas.width, (GLsizei)atlas.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 atlas.rgba);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    mFlowerAtlas.width = (int)atlas.width;
    mFlowerAtlas.height = (int)atlas.height;
    mFlowerAtlasVersion = atlas.version;
}

} // namespace Fast
#endif
