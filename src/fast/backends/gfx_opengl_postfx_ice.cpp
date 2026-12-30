#ifdef ENABLE_OPENGL

#include "fast/backends/gfx_opengl_postfx.h"
#include "gfx_opengl_postfx_internal.h"
#include "gfx_opengl_postfx_plants.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace Fast {

namespace {

// Spikes a crystal has at most, each a triangle
constexpr int kIceSpikes = 7;
constexpr int kIceVerts = kIceSpikes * 3;
// Crystals grow far closer together than other plants, so large triangles are split into patches of at most this area,
// each culled and thinned out on its own, over and over up to this often
constexpr float kIcePatchArea = 600.0f;
constexpr int kIcePatchSplits = 8;
// How far past their size crystals reach, the largest of them grown to fill in as the rest thin out
constexpr float kIceTallestScale = 2.6f;
// Every crystal grows out to this far off. Past it the share that does falls as the distance to this power, whatever
// their reach, so a further reach adds few.
constexpr float kIceFullDistance = 120.0f;
constexpr float kIceThinPower = 1.5f;
// Surfaces facing up this far take shadows as the ground's grass does (as the interpreter tells ground from walls)
constexpr float kGroundFacing = 0.5f;

float IceSpacing(const PostFxSettings& s) {
    return std::max(s.iceSpacing, 0.5f);
}

// A triangle's corners, each its place and both textures' coordinates, as patches of it are split off
using PatchCorner = std::array<float, 7>;
using PatchCorners = std::array<PatchCorner, 3>;

PatchCorners CornersOf(const PlantTriangle& t) {
    PatchCorners p;
    for (int k = 0; k < 3; k++) {
        std::copy(t.corners[k], t.corners[k] + p[k].size(), p[k].begin());
    }
    return p;
}

PatchCorner Middle(const PatchCorner& a, const PatchCorner& b) {
    PatchCorner middle;
    for (size_t i = 0; i < middle.size(); i++) {
        middle[i] = (a[i] + b[i]) * 0.5f;
    }
    return middle;
}

// A quarter of a patch, split at the middles of its sides: the one at each corner, then the one between them, turned
// about, as the shader lays them out (PatchToTriangle)
PatchCorners QuarterOf(const PatchCorners& p, int quarter) {
    const auto ab = Middle(p[0], p[1]), ac = Middle(p[0], p[2]), bc = Middle(p[1], p[2]);
    switch (quarter) {
        case 0:
            return { p[0], ab, ac };
        case 1:
            return { ab, p[1], bc };
        case 2:
            return { ac, bc, p[2] };
        default:
            return { bc, ac, ab };
    }
}

// Whether the growth maps may paint crystals anywhere on a patch
bool IsPainted(const PostFxGroundMaterial& m, const PatchCorners& p) {
    for (int i = 0; i < 2; i++) {
        if (m.iceCells[i] == nullptr) {
            continue;
        }
        float from[2], to[2];
        for (int j = 0; j < 2; j++) {
            const int k = 3 + i * 2 + j; // Each corner's uv for texture i follows its place
            from[j] = std::min({ p[0][k], p[1][k], p[2][k] });
            to[j] = std::max({ p[0][k], p[1][k], p[2][k] });
        }
        if (m.iceCells[i]->AnyIn(from, to, m.wrap[i])) {
            return true;
        }
    }
    return false;
}

// How many of a patch's crystals can show this far off, the first of them (the shader's VanishDistance)
int CrystalsAt(int count, float dist) {
    return (int)std::ceil(count * std::min(std::pow(kIceFullDistance / std::max(dist, 1.0f), kIceThinPower), 1.0f));
}

// What the patches of a triangle share
struct IceTriangle {
    const PostFxFrame& frame;
    const PostFxGroundMaterial& material;
    int tri;
    float cellArea; // Of a crystal
    float reach;
    float pad; // How far crystals stand out of it
};

// The instances that draw a patch's crystals, after splitting it as far as it needs
void AddIcePatch(const IceTriangle& t, const PatchCorners& corners, float area, int code, int splits,
                 std::vector<int32_t>& out) {
    const PlantTriangle patch = { { corners[0].data(), corners[1].data(), corners[2].data() }, area, {} };
    float distSq;
    if (!TriangleShows(t.frame, patch, t.reach, t.pad, distSq) || !IsPainted(t.material, corners)) {
        return;
    }
    if (area > kIcePatchArea && splits < kIcePatchSplits) {
        for (int quarter = 0; quarter < 4; quarter++) {
            AddIcePatch(t, QuarterOf(corners, quarter), area * 0.25f, code * 4 + quarter, splits + 1, out);
        }
        return;
    }
    const int count = (int)std::ceil(area / t.cellArea);
    const int shown = CrystalsAt(count, std::sqrt(distSq));
    for (int first = 0; first < shown; first += kGrassClumpsPerInstance) {
        out.insert(out.end(), { t.tri, code, first, count });
    }
}

} // namespace

// The crystals' layout, with that of the plants on walls they are placed as
const char* IceShaderDefines() {
    static const std::string defines =
        std::string(WallShaderDefines()) + "#define ICE_KIND " + std::to_string(kPostFxIceKind) +
        "\n#define ICE_SPIKES " + std::to_string(kIceSpikes) + "\n#define GROUND_FACING " +
        std::to_string(kGroundFacing) + "\n#define ICE_FULL_DISTANCE " + std::to_string(kIceFullDistance) +
        "\n#define ICE_THIN_POWER " + std::to_string(kIceThinPower) + "\n";
    return defines.c_str();
}

// Crystals grow on ground and walls whose growth maps paint them
bool PostFxOGL::WantsIceCrystals(const PostFxFrame& frame) {
    return PostFxWantsIceCrystals(frame.params->settings) &&
           (AnyBatchGrows(frame.groundBatches, frame.groundBatchCount, kPostFxIceCrystals) ||
            AnyBatchGrows(frame.wallBatches, frame.wallBatchCount, kPostFxIceCrystals));
}

// The crystals within their reach that show in the camera's view. WantsIceCrystals said they grow.
void PostFxOGL::DrawIceCrystals(const FramebufferOGL& target, const PostFxFrame& frame) {
    if (!Ready(mIceProgram)) {
        return;
    }
    const PostFxSettings& s = frame.params->settings;
    mIceSurfaces.Clear();
    mIceSurfaces.Gather(frame.groundVerts, frame.groundBatches, frame.groundBatchCount, kPostFxIceCrystals);
    mIceSurfaces.Gather(frame.wallVerts, frame.wallBatches, frame.wallBatchCount, kPostFxIceCrystals);
    FindIceInstances(frame);
    if (mIce.clumps.empty()) {
        return;
    }
    EnsurePlantBuffers();
    UploadTriangles(mIceSurfaces.tris, mIceSurfaces.verts.data(), mIceSurfaces.VertCount());
    BeginPlantPass(target, frame);
    BindTexture(kUnitPlantTris, mIceSurfaces.tris.texture.id);
    glBindVertexArray(mPlantVao);
    glBindBuffer(GL_ARRAY_BUFFER, mPlantClumpVbo);
    SetPlantUniforms(mIceProgram, frame, s.iceDistance);
    SetSurfaceLightUniforms(mIceProgram, frame);
    glUniform2f(mIceProgram.Loc("uIce"), std::clamp(s.iceCoverage, 0.0f, 1.0f), s.iceSize);
    const auto draw = [&] {
        DrawPlantInstances(mIceProgram, mIceSurfaces.batches.data(), mIce, kIceVerts, kGrassClumpsPerInstance, false,
                           GL_TRIANGLES);
    };
    if (s.iceOpacity >= 1.0f) {
        draw();
        return;
    }
    // Every layer's color goes over what is behind it, in front of others or not, so that more of them cover more.
    // Then the frontmost lay down their depth and G-buffer, as if solid.
    glDepthMask(GL_FALSE);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glEnable(GL_BLEND);
    glBlendColor(0.0f, 0.0f, 0.0f, s.iceOpacity);
    glBlendFunc(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA);
    draw();
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glColorMaski(0, GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
    draw();
    glColorMaski(0, GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

// The heights parallax carves a material's surface to. Its normal maps wrap as they were last drawn, like the surface.
void PostFxOGL::BindPlantHeights(Program& p, const PostFxGroundMaterial& m) {
    float depths[2];
    for (int t = 0; t < 2; t++) {
        BindTexture(t == 0 ? kUnitHeights0 : kUnitHeights1, m.heightMaps[t]);
        depths[t] = m.heightMaps[t] != 0 ? m.heightDepths[t] * mParallaxDepth : 0.0f;
    }
    glUniform2f(p.Loc("uHeightDepths"), depths[0], depths[1]);
}

// A crystal to about every spacing's square of the surfaces
void PostFxOGL::FindIceInstances(const PostFxFrame& frame) {
    const PostFxSettings& s = frame.params->settings;
    const float cellArea = IceSpacing(s) * IceSpacing(s);
    const float pad = s.iceSize * kIceTallestScale;
    mIce.clumps.clear();
    mIce.draws.clear();
    FindPlantInstances(
        mIceSurfaces.batches.data(), mIceSurfaces.batches.size(), kPostFxIceCrystals, mIce, [&](size_t batch, int tri) {
            const PlantTriangle whole = TriangleOf(mIceSurfaces.verts.data(), tri);
            AddIcePatch({ frame, mIceSurfaces.batches[batch].material, tri, cellArea, s.iceDistance, pad },
                        CornersOf(whole), whole.area, 1, 0, mIce.clumps);
        });
}

} // namespace Fast
#endif
