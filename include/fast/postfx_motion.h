#pragma once

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace Fast {

// How far each actor's vertices moved since the last world, for TAA to follow them back by. Between an actor's markers
// the model matrices its vertices load with are kept in the order it loads them; the one in the same place of the same
// actor's list last world is where those vertices were then. Vertices outside any actor, or of one new this world, are
// taken to have stayed where they are, as the rooms have.
class PostFxMotion {
  public:
    // Each world, whether it tracks motion: only while its opaque part draws into a motion target
    void BeginWorld(bool on);
    void EndWorld();
    void BeginActor(const void* actor);
    void EndActor();

    // Drawing an actor's opaque surfaces, whose vertices carry their motion
    bool InActor() const {
        return mActor != nullptr;
    }
    // The model matrix vertices load with from now on. Inline: it runs for every matrix the game loads.
    void SetModel(const float model[4][4]) {
        if (mActor != nullptr) {
            AddModel(model);
        }
    }
    // Where a vertex at object position ob was last world less where it is now, at world. False, leaving out as it is,
    // for one taken to have stayed.
    template <typename T> bool VertexMotion(const T ob[3], const float world[3], float out[3]) const {
        if (mPrevModel == nullptr) {
            return false;
        }
        const Matrix& m = *mPrevModel;
        for (int j = 0; j < 3; j++) {
            out[j] = ob[0] * m[0][j] + ob[1] * m[1][j] + ob[2] * m[2][j] + m[3][j] - world[j];
        }
        return true;
    }

  private:
    using Matrix = std::array<std::array<float, 4>, 4>;
    // An actor's matrices in this world and the last, by the world's parity
    struct ActorModels {
        std::vector<Matrix> models[2];
        uint32_t world[2] = {}; // Worlds count from 1
    };

    void AddModel(const float model[4][4]);
    void ForgetGoneActors();

    bool mOn = false;
    uint32_t mWorld = 0;
    std::unordered_map<const void*, ActorModels> mActors;
    ActorModels* mActor = nullptr;      // The actor being drawn
    const Matrix* mPrevModel = nullptr; // Last world's matrix of the vertices loading now, null without one
};

} // namespace Fast
