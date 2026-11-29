#ifdef ENABLE_OPENGL
#pragma once

#include <chrono>
#include <cstdint>
#include <string>

#include "fast/backends/gfx_opengl_postfx.h"

namespace Fast {

// Dev aids, off unless their environment variables are set:
// LUS_POSTFX_SHADER_DIR=<dir> overrides and hot-reloads shaders from <dir>/<name>.glsl
// LUS_POSTFX_CAPTURE_DIR=<dir> writes the finished world image there as a TGA every few seconds, and logs GPU time
// per stage and for grass, and GL errors
class PostFxDevTools {
  public:
    PostFxDevTools();

    std::string LoadShaderOverride(const char* name, int64_t* mtime) const;
    // Marks overridden shaders that changed on disk for recompiling
    void ReloadChangedShaders(PostFxOGL& fx);
    void BeginStage(int stage);
    void EndStage(PostFxOGL& fx, const FramebufferOGL& target, const PostFxFrame& frame);
    // Grass draws apart from the stages, before the opaque one
    void BeginGrass();
    void EndGrass();

  private:
    struct StageTimer {
        GLuint query = 0;
        bool running = false;
        bool pending = false;
        double totalMs = 0.0;
        int samples = 0;
    };

    static constexpr uint32_t kReloadCheckPeriod = 60; // Stages
    static constexpr uint32_t kReportPeriod = 120;     // Frames
    static constexpr int kMaxPendingErrors = 64;
    static constexpr int kMaxErrorsReported = 10;

    StageTimer& Timer(int stage);
    void LogFrame(const PostFxFrame& frame);
    void BeginTiming(StageTimer& t);
    void EndTiming(StageTimer& t);
    void LogTimings();
    void DumpCapture(PostFxOGL& fx, const FramebufferOGL& target);

    std::string mShaderDir;
    std::string mCaptureDir;
    uint32_t mReloadCheckCounter = 0;
    int mErrorsReported = 0;
    StageTimer mTimers[3]; // Opaque stage, world stage, grass
    std::chrono::steady_clock::time_point mLastReport = std::chrono::steady_clock::now();
    int mFramesSinceReport = 0;
};

} // namespace Fast
#endif
