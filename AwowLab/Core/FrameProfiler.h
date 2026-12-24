#pragma once
// Frame profiler: what each frame costs, on every screen, in every build.
//
// Ctrl+Shift+P shows the panel. While it is off, a timed section costs one
// flag check and nothing is recorded or allocated.
//
//   { FRAME_PROFILE_SCOPE("Scene"); /* code */ }
//
// The renderer marks each frame's start and end and hands over the GPU's own
// timings; the panel (UIManager's FrameProfilerPanel.cpp) draws the rest.

#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>
#include <vector>

namespace perf {

using Clock = std::chrono::steady_clock;

inline double msBetween(Clock::time_point a, Clock::time_point b) {
    return std::chrono::duration<double, std::milli>(b - a).count();
}

// One frame, as the panel's graph and percentiles read it
struct FrameSample {
    float intervalMs = 0.0f;  // start to start: what the user sees
    float cpuMs = 0.0f;       // work on the render thread, not counting waits
    float waitMs = 0.0f;      // waiting for the GPU or the display
    float gpuMs = -1.0f;      // the GPU's own time for the frame, -1 when unknown
    float gpuSceneMs = -1.0f;
};

struct Section {
    const char* name = nullptr;
    int depth = 0;
    int parent = -1;  // the section it ran inside, -1 for none
    double thisFrameMs = 0.0;
    double windowMs = 0.0;   // summed over the current half second
    double windowMaxMs = 0.0;
    // What the panel shows: the last half second
    double shownAvgMs = 0.0;
    double shownMaxMs = 0.0;
    bool shownSeen = false;
};

struct State {
    static constexpr int kMaxSections = 96;
    static constexpr int kHistory = 600;  // 20 s at 30 frames a second

    bool on = false;
    std::thread::id renderThread;

    Section sections[kMaxSections];
    int sectionCount = 0;
    int depth = 0;
    int stack[32] = {};  // the open sections, innermost last

    bool inFrame = false;
    Clock::time_point frameStart{};
    Clock::time_point lastFrameStart{};
    double frameWaitMs = 0.0;

    bool haveLastFrame = false;

    std::vector<FrameSample> history;  // ring, sized only while on
    int historyNext = 0;
    int historyCount = 0;
    Clock::time_point windowStart{};
    Clock::time_point waitStart{};
    int windowFrames = 0;
};

inline State& state() {
    static State s;
    return s;
}

inline bool enabled() { return state().on; }

void setEnabled(bool on);

// Registered once per call site, by the macro's static
inline int section(const char* name) {
    State& s = state();
    for (int i = 0; i < s.sectionCount; ++i) {
        if (std::strcmp(s.sections[i].name, name) == 0) return i;
    }
    if (s.sectionCount >= State::kMaxSections) return -1;
    s.sections[s.sectionCount].name = name;
    return s.sectionCount++;
}

class Scope {
public:
    explicit Scope(int id) {
        State& s = state();
        if (!s.on || id < 0 || std::this_thread::get_id() != s.renderThread) return;
        id_ = id;
        start_ = Clock::now();
        const int parent = s.depth > 0 ? s.stack[s.depth - 1] : -1;
        if (parent != id) s.sections[id].parent = parent;  // recursion keeps the outer parent
        s.sections[id].depth = s.depth;
        if (s.depth < 32) s.stack[s.depth] = id;
        ++s.depth;
    }
    ~Scope() {
        if (id_ < 0) return;
        State& s = state();
        if (s.depth > 0) --s.depth;
        s.sections[id_].thisFrameMs += msBetween(start_, Clock::now());
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    int id_ = -1;
    Clock::time_point start_{};
};

// The renderer's hooks. Waits are timed apart so CPU work stays CPU work.
void frameStart();
void waitBegin();
void waitEnd();
void frameEnd();
void gpuFrame(double totalMs, double sceneMs);  // a frame or two late, when its queries land

}  // namespace perf

#define FRAME_PROFILE_CONCAT_IMPL(a, b) a##b
#define FRAME_PROFILE_CONCAT(a, b) FRAME_PROFILE_CONCAT_IMPL(a, b)
#define FRAME_PROFILE_SCOPE(name)                                                              \
    static const int FRAME_PROFILE_CONCAT(_frameSection, __LINE__) = perf::section(name);     \
    perf::Scope FRAME_PROFILE_CONCAT(_frameTimer, __LINE__)(FRAME_PROFILE_CONCAT(_frameSection, __LINE__))

namespace perf {

// Debug builds: the floor point under the mouse, in a small box at the top left
void renderFloorReadout(float worldX, float worldY);

}  // namespace perf
