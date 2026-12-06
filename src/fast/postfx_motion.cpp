#include "fast/postfx_motion.h"

#include <algorithm>
#include <cstring>
#include <iterator>

namespace Fast {

namespace {

// Actors not drawn for this many worlds are forgotten, now and then, as their memory may hold another actor by then
constexpr uint32_t kForgetAfterWorlds = 2;
constexpr uint32_t kForgetSweepWorlds = 256;

} // namespace

void PostFxMotion::BeginWorld(bool on) {
    mWorld++;
    mOn = on;
    mActor = nullptr;
    mPrevModel = nullptr;
    if (mWorld % kForgetSweepWorlds == 0) {
        ForgetGoneActors();
    }
}

void PostFxMotion::EndWorld() {
    mOn = false;
    EndActor();
}

// An actor drawn into both of the game's lists is opened twice a world, its list carrying on from where it left off
void PostFxMotion::BeginActor(const void* actor) {
    EndActor();
    if (!mOn || actor == nullptr) {
        return;
    }
    ActorModels& a = mActors[actor];
    int cur = mWorld & 1;
    if (a.world[cur] != mWorld) {
        a.world[cur] = mWorld;
        a.models[cur].clear();
    }
    mActor = &a;
}

void PostFxMotion::EndActor() {
    mActor = nullptr;
    mPrevModel = nullptr;
}

void PostFxMotion::AddModel(const float model[4][4]) {
    int cur = mWorld & 1, prev = cur ^ 1;
    std::vector<Matrix>& models = mActor->models[cur];
    size_t index = models.size();
    Matrix& m = models.emplace_back();
    std::memcpy(m.data(), model, sizeof(m));
    const std::vector<Matrix>& prevModels = mActor->models[prev];
    bool seenLastWorld = mActor->world[prev] == mWorld - 1;
    mPrevModel = seenLastWorld && index < prevModels.size() ? &prevModels[index] : nullptr;
}

void PostFxMotion::ForgetGoneActors() {
    for (auto it = mActors.begin(); it != mActors.end();) {
        const ActorModels& a = it->second;
        it = mWorld - std::max(a.world[0], a.world[1]) > kForgetAfterWorlds ? mActors.erase(it) : std::next(it);
    }
}

} // namespace Fast
