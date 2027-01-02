#ifdef ENABLE_OPENGL

#include "gfx_opengl_postfx_devtools.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <vector>

#include <spdlog/spdlog.h>

namespace Fast {

PostFxDevTools::PostFxDevTools() {
    if (const char* dir = std::getenv("LUS_POSTFX_SHADER_DIR")) {
        mShaderDir = dir;
    }
    if (const char* dir = std::getenv("LUS_POSTFX_CAPTURE_DIR")) {
        mCaptureDir = dir;
    }
    // A run of frames close together, to see things move
    if (const char* every = std::getenv("LUS_POSTFX_CAPTURE_EVERY")) {
        mSequenceEvery = (uint32_t)std::max(std::atoi(every), 0);
    }
}

std::string PostFxDevTools::LoadShaderOverride(const char* name, int64_t* mtime) const {
    *mtime = -1;
    if (mShaderDir.empty()) {
        return {};
    }
    std::string path = mShaderDir + "/" + name + ".glsl";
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

void PostFxDevTools::ReloadChangedShaders(PostFxOGL& fx) {
    if (mShaderDir.empty() || (++mReloadCheckCounter % kReloadCheckPeriod) != 0) {
        return;
    }
    for (PostFxOGL::Program* p : fx.mPrograms) {
        struct stat st;
        std::string path = mShaderDir + "/" + p->name + ".glsl";
        int64_t mtime = stat(path.c_str(), &st) == 0 ? (int64_t)st.st_mtime : -1;
        if (p->compiled && mtime != p->overrideMtime) {
            SPDLOG_INFO("PostFx: reloading {}", p->name);
            p->compiled = false;
        }
    }
}

void PostFxDevTools::BeginStage(int stage) {
    if (mCaptureDir.empty()) {
        return;
    }
    // Drop errors raised earlier in the frame so EndStage only reports our own
    for (int i = 0; i < kMaxPendingErrors && glGetError() != GL_NO_ERROR; i++) {}
    BeginTiming(Timer(stage));
}

void PostFxDevTools::EndStage(PostFxOGL& fx, const FramebufferOGL& target, const PostFxFrame& frame) {
    if (mCaptureDir.empty()) {
        return;
    }
    EndTiming(Timer(frame.stage));
    if (frame.stage == POSTFX_STAGE_WORLD_END) {
        LogTimings();
        if ((fx.mFrame % kReportPeriod) == 0) {
            DumpCapture(fx, target, "capture_" + std::to_string(fx.mFrame / kReportPeriod));
            LogFrame(frame);
        } else if (mSequenceEvery > 0 && (fx.mFrame % mSequenceEvery) == 0) {
            char name[32];
            snprintf(name, sizeof(name), "frame_%06u", fx.mFrame);
            DumpCapture(fx, target, name);
        }
    }
    GLenum err = glGetError();
    if (err != GL_NO_ERROR && mErrorsReported++ < kMaxErrorsReported) {
        SPDLOG_ERROR("PostFx: GL error 0x{:x} in stage {}", err, frame.stage);
    }
}

PostFxDevTools::TimerId PostFxDevTools::PassTimer(Pass pass) {
    switch (pass) {
        case kGrassPass:
            return kGrassTimer;
        case kGroundMapPass:
            return kGroundMapTimer;
        case kAirPass:
            return kAirTimer;
        case kWaterPass:
            return kWaterTimer;
        case kFallPass:
            return kFallTimer;
        case kFlamePass:
            return kFlameTimer;
        case kBlastPass:
            return kBlastTimer;
    }
    return kAirTimer;
}

const char* PostFxDevTools::PassName(Pass pass) {
    switch (pass) {
        case kGrassPass:
            return "grass";
        case kGroundMapPass:
            return "ground map";
        case kAirPass:
            return "air";
        case kWaterPass:
            return "water";
        case kFallPass:
            return "falls";
        case kFlamePass:
            return "flames";
        case kBlastPass:
            return "explosions";
    }
    return "unknown";
}

void PostFxDevTools::BeginPass(Pass pass) {
    if (mCaptureDir.empty()) {
        return;
    }
    for (int i = 0; i < kMaxPendingErrors && glGetError() != GL_NO_ERROR; i++) {}
    BeginTiming(mTimers[PassTimer(pass)]);
}

void PostFxDevTools::EndPass(Pass pass) {
    if (mCaptureDir.empty()) {
        return;
    }
    EndTiming(mTimers[PassTimer(pass)]);
    GLenum err = glGetError();
    if (err != GL_NO_ERROR && mErrorsReported++ < kMaxErrorsReported) {
        SPDLOG_ERROR("PostFx: GL error 0x{:x} in the {} pass", err, PassName(pass));
    }
}

void PostFxDevTools::EndSplit(PostFxOGL& fx, const FramebufferOGL& target) {
    if (!mCaptureDir.empty() && (fx.mFrame % kReportPeriod) == 0) {
        DumpCapture(fx, target, "split_" + std::to_string(fx.mFrame / kReportPeriod));
    }
}

double PostFxDevTools::AverageMs(TimerId id) const {
    return mTimers[id].totalMs / std::max(mTimers[id].samples, 1);
}

PostFxDevTools::StageTimer& PostFxDevTools::Timer(int stage) {
    return mTimers[stage == POSTFX_STAGE_OPAQUE_END ? kOpaqueTimer : kWorldTimer];
}

void PostFxDevTools::LogFrame(const PostFxFrame& frame) {
    const float* l = frame.params->lightDir;
    SPDLOG_INFO("PostFx: light dir ({:.2f}, {:.2f}, {:.2f}) eye ({:.0f}, {:.0f}, {:.0f}) casters {} water {}", l[0],
                l[1], l[2], frame.eye[0], frame.eye[1], frame.eye[2], frame.casterVertCount / 3,
                frame.params->numWaterPlanes);
    for (int i = 0; i < frame.params->numWaterPlanes; i++) {
        const PostFxWaterPlane& w = frame.params->waterPlanes[i];
        SPDLOG_INFO("PostFx: water at y {:.0f} over x {:.0f} to {:.0f}, z {:.0f} to {:.0f}", w.y, w.minX, w.maxX,
                    w.minZ, w.maxZ);
    }
    const PostFxUnderwater& under = frame.params->underwater;
    SPDLOG_INFO("PostFx: underwater {} color ({:.0f}, {:.0f}, {:.0f}) fog halfway {:.0f}", under.on,
                under.color[0] * 255.0f, under.color[1] * 255.0f, under.color[2] * 255.0f, under.fogHalfway);
    SPDLOG_INFO("PostFx: caster chunks {} cutout batches {}", frame.casterChunkCount, frame.cutoutBatchCount);
    const PostFxSky& sky = frame.params->sky;
    SPDLOG_INFO("PostFx: rain {:.2f}", frame.params->rain);
    SPDLOG_INFO("PostFx: cloud cover {:.2f} at y {:.0f}, stars {:.2f}, beams {}", sky.cloudCover, sky.cloudBaseY,
                sky.starAmount, sky.numBeams);
    for (int i = 0; i < sky.numBeams; i++) {
        const PostFxBeam& b = sky.beams[i];
        SPDLOG_INFO(
            "PostFx: beam from ({:.0f}, {:.0f}, {:.0f}) along ({:.2f}, {:.2f}, {:.2f}), {:.0f} long, color {:.2f}",
            b.origin[0], b.origin[1], b.origin[2], b.dir[0], b.dir[1], b.dir[2], b.length, b.color[0]);
    }
}

// Timer queries and BGRA readback are desktop GL only
#ifndef USE_OPENGLES
// Results are read only once they've come back, so reading them never stalls the frame
void PostFxDevTools::CollectTimings(StageTimer& t) {
    while (!t.pending.empty()) {
        auto [query, frame] = t.pending.front();
        GLuint available = 0;
        glGetQueryObjectuiv(query, GL_QUERY_RESULT_AVAILABLE, &available);
        if (!available) {
            return;
        }
        GLuint64 ns = 0;
        glGetQueryObjectui64v(query, GL_QUERY_RESULT, &ns);
        t.totalMs += ns / 1.0e6;
        if (frame != t.lastFrame) {
            t.samples++;
            t.lastFrame = frame;
        }
        t.idle.push_back(query);
        t.pending.pop_front();
    }
}

void PostFxDevTools::BeginTiming(StageTimer& t) {
    CollectTimings(t);
    if (t.pending.size() >= kMaxPendingQueries) {
        return;
    }
    if (t.idle.empty()) {
        GLuint query = 0;
        glGenQueries(1, &query);
        t.idle.push_back(query);
    }
    t.running = t.idle.back();
    t.idle.pop_back();
    glBeginQuery(GL_TIME_ELAPSED, t.running);
}

void PostFxDevTools::EndTiming(StageTimer& t) {
    if (t.running != 0) {
        glEndQuery(GL_TIME_ELAPSED);
        t.pending.emplace_back(t.running, mFrameIndex);
        t.running = 0;
    }
}

void PostFxDevTools::LogTimings() {
    mFrameIndex++;
    mFramesSinceReport++;
    if (mTimers[kOpaqueTimer].samples < (int)kReportPeriod) {
        return;
    }
    auto now = std::chrono::steady_clock::now();
    double seconds = std::chrono::duration<double>(now - mLastReport).count();
    SPDLOG_INFO("PostFx: opaque stage {:.2f} ms, world stage {:.2f} ms, grass {:.2f} ms, ground map {:.2f} ms, "
                "air {:.2f} ms, water {:.2f} ms, falls {:.2f} ms, flames {:.2f} ms, explosions {:.2f} ms (GPU avg per "
                "frame over {} frames), {:.0f} fps",
                AverageMs(kOpaqueTimer), AverageMs(kWorldTimer), AverageMs(kGrassTimer), AverageMs(kGroundMapTimer),
                AverageMs(kAirTimer), AverageMs(kWaterTimer), AverageMs(kFallTimer), AverageMs(kFlameTimer),
                AverageMs(kBlastTimer), mTimers[kOpaqueTimer].samples, mFramesSinceReport / std::max(seconds, 1e-6));
    mLastReport = now;
    mFramesSinceReport = 0;
    for (StageTimer& timer : mTimers) {
        timer.totalMs = 0.0;
        timer.samples = 0;
    }
}

void PostFxDevTools::DumpCapture(PostFxOGL& fx, const FramebufferOGL& target, const std::string& name) {
    fx.CaptureScene(target, fx.mWorldScene, true, false);
    int w = fx.mWorldScene.Color().width, h = fx.mWorldScene.Color().height;
    std::vector<uint8_t> pixels((size_t)w * h * 4);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fx.mWorldScene.fbo);
    glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, pixels.data());

    uint8_t header[18] = {};
    header[2] = 2; // Uncompressed true-color
    header[12] = w & 0xFF;
    header[13] = (w >> 8) & 0xFF;
    header[14] = h & 0xFF;
    header[15] = (h >> 8) & 0xFF;
    header[16] = 32;
    header[17] = 8;
    std::string path = mCaptureDir + "/" + name + ".tga";
    std::ofstream file(path, std::ios::binary);
    file.write((const char*)header, sizeof(header));
    file.write((const char*)pixels.data(), pixels.size());
}
#else
void PostFxDevTools::CollectTimings(StageTimer& t) {
}

void PostFxDevTools::BeginTiming(StageTimer& t) {
}

void PostFxDevTools::EndTiming(StageTimer& t) {
}

void PostFxDevTools::LogTimings() {
}

void PostFxDevTools::DumpCapture(PostFxOGL& fx, const FramebufferOGL& target, const std::string& name) {
}
#endif

} // namespace Fast
#endif
