#ifdef ENABLE_OPENGL
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "fast/backends/gfx_opengl_postfx.h"

namespace Fast {

// Dev aids, off unless their environment variables are set:
// LUS_POSTFX_SHADER_DIR=<dir> overrides and hot-reloads shaders from <dir>/<name>.glsl
// LUS_POSTFX_CAPTURE_DIR=<dir> writes the finished world image there as a TGA every few seconds (and the split view's
// frame), and logs GPU time per stage and for grass, and GL errors
class PostFxDevTools {
  public:
    PostFxDevTools();

    std::string LoadShaderOverride(const char* name, int64_t* mtime) const;
    // Marks overridden shaders that changed on disk for recompiling
    void ReloadChangedShaders(PostFxOGL& fx);
    void BeginStage(int stage);
    void EndStage(PostFxOGL& fx, const FramebufferOGL& target, const PostFxFrame& frame);
    // Passes run apart from the stages: grass before the opaque one, its ground map and the air after the world one,
    // and water surfaces, waterfalls, flames and explosions where the game draws its own
    enum Pass { kGrassPass, kGroundMapPass, kAirPass, kWaterPass, kFallPass, kFlamePass, kBlastPass };
    void BeginPass(Pass pass);
    void EndPass(Pass pass);
    // The Shaders Off | On view, once its frame is drawn: captured beside the world image it was captured with
    void EndSplit(PostFxOGL& fx, const FramebufferOGL& target);

  private:
    enum TimerId {
        kOpaqueTimer,
        kWorldTimer,
        kGrassTimer,
        kGroundMapTimer,
        kAirTimer,
        kWaterTimer,
        kFallTimer,
        kFlameTimer,
        kBlastTimer,
        kTimerCount
    };
    static TimerId PassTimer(Pass pass);
    static const char* PassName(Pass pass);
    // Sums each frame's timings of a stage or pass, which may run several times a frame
    struct StageTimer {
        GLuint running = 0;
        std::vector<GLuint> idle;
        std::deque<std::pair<GLuint, uint32_t>> pending; // Queries not yet read back, with the frames they timed
        uint32_t lastFrame = UINT32_MAX;                 // The last frame read back
        double totalMs = 0.0;
        int samples = 0; // Frames timed
    };

    static constexpr uint32_t kReloadCheckPeriod = 60; // Stages
    static constexpr uint32_t kReportPeriod = 120;     // Frames
    static constexpr int kMaxPendingErrors = 64;
    static constexpr int kMaxErrorsReported = 10;
    static constexpr size_t kMaxPendingQueries = 64;

    StageTimer& Timer(int stage);
    void LogFrame(const PostFxFrame& frame);
    void CollectTimings(StageTimer& t);
    void BeginTiming(StageTimer& t);
    void EndTiming(StageTimer& t);
    double AverageMs(TimerId id) const;
    void LogTimings();
    void DumpCapture(PostFxOGL& fx, const FramebufferOGL& target, const std::string& name);

    std::string mShaderDir;
    std::string mCaptureDir;
    uint32_t mSequenceEvery = 0; // Frames between the frames of a captured sequence, 0 for none
    uint32_t mReloadCheckCounter = 0;
    int mErrorsReported = 0;
    StageTimer mTimers[kTimerCount];
    std::chrono::steady_clock::time_point mLastReport = std::chrono::steady_clock::now();
    int mFramesSinceReport = 0;
    uint32_t mFrameIndex = 0; // Counts the frames LogTimings saw
};

} // namespace Fast
#endif
