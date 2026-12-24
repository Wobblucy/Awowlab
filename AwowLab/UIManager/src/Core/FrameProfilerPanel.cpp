#include "Core/FrameProfilerPanel.h"
#include "Core/FrameProfiler.h"
#include "AwlUI/Layout.h"
#include "AwlUI/Text.h"
#include "AwlUI/Theme.h"
#include "AwlUI/Widgets.h"
#include <imgui.h>
#include <algorithm>
#include <cstdio>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>

namespace perf {

namespace {

constexpr double kWindowSeconds = 0.5;   // sections and process figures refresh this often
constexpr double kStatsMs = 5000.0;      // frame times are read over the last 5 s

std::function<uint64_t()> gGpuMemory;

// Scratch for the panel, freed with the history when it is turned off
std::vector<float> gIntervals;
std::vector<float> gGraph;

struct ProcessReading {
    bool valid = false;
    double corePct = 0.0;   // of one core
    double totalPct = 0.0;  // of the whole machine
    uint64_t workingSet = 0;
    uint64_t privateBytes = 0;
    uint64_t gpuMemory = 0;
};

ProcessReading gProcess;
Clock::time_point gLastRead{};
uint64_t gLastCpu100ns = 0;
bool gHaveLastCpu = false;

uint64_t processCpu100ns() {
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
    const auto value = [](const FILETIME& f) {
        return (static_cast<uint64_t>(f.dwHighDateTime) << 32) | f.dwLowDateTime;
    };
    return value(kernel) + value(user);
}

void readProcess(Clock::time_point now) {
    const uint64_t cpu = processCpu100ns();
    if (gHaveLastCpu) {
        const double wallMs = msBetween(gLastRead, now);
        if (wallMs > 0.0) {
            gProcess.corePct = (static_cast<double>(cpu - gLastCpu100ns) / 10000.0) / wallMs * 100.0;
            SYSTEM_INFO info;
            GetSystemInfo(&info);
            gProcess.totalPct = gProcess.corePct / std::max<DWORD>(1, info.dwNumberOfProcessors);
            gProcess.valid = true;
        }
    }
    gLastCpu100ns = cpu;
    gHaveLastCpu = true;
    gLastRead = now;

    PROCESS_MEMORY_COUNTERS_EX memory{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
                             sizeof(memory))) {
        gProcess.workingSet = memory.WorkingSetSize;
        gProcess.privateBytes = memory.PrivateUsage;
    }
    gProcess.gpuMemory = gGpuMemory ? gGpuMemory() : 0;
}

ImVec4 costColour(double ms) {
    if (ms > 5.0) return awlui::theme::Danger;
    if (ms > 2.0) return awlui::theme::Warn;
    return awlui::theme::TextPrimary;
}

double percentile(std::vector<float>& values, double p) {
    if (values.empty()) return 0.0;
    const size_t at = static_cast<size_t>(p * static_cast<double>(values.size() - 1) + 0.5);
    std::nth_element(values.begin(), values.begin() + static_cast<long>(at), values.end());
    return values[at];
}

double megabytes(uint64_t bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); }

}  // namespace

void setEnabled(bool on) {
    State& s = state();
    if (s.on == on) return;
    s.on = on;
    s.inFrame = false;
    s.haveLastFrame = false;
    s.depth = 0;
    s.historyNext = 0;
    s.historyCount = 0;
    s.windowFrames = 0;
    for (int i = 0; i < s.sectionCount; ++i) {
        Section& section = s.sections[i];
        section.thisFrameMs = section.windowMs = section.windowMaxMs = 0.0;
        section.shownAvgMs = section.shownMaxMs = 0.0;
        section.shownSeen = false;
    }
    if (on) {
        s.history.assign(State::kHistory, FrameSample{});
        // The first figures after a tenth of a second, not a full window
        s.windowStart = Clock::now() - std::chrono::milliseconds(static_cast<int>(kWindowSeconds * 1000.0) - 100);
        gHaveLastCpu = false;
        gProcess = ProcessReading{};
    } else {
        // Nothing stays allocated while the panel is off
        std::vector<FrameSample>().swap(s.history);
        std::vector<float>().swap(gIntervals);
        std::vector<float>().swap(gGraph);
    }
}

void frameStart() {
    State& s = state();
    s.renderThread = std::this_thread::get_id();
    if (!s.on) return;
    s.frameStart = Clock::now();
    s.frameWaitMs = 0.0;
    s.inFrame = true;
    s.depth = 0;
    for (int i = 0; i < s.sectionCount; ++i) s.sections[i].thisFrameMs = 0.0;
}

void waitBegin() {
    State& s = state();
    if (s.on && s.inFrame) s.waitStart = Clock::now();
}

void waitEnd() {
    State& s = state();
    if (s.on && s.inFrame) s.frameWaitMs += msBetween(s.waitStart, Clock::now());
}

void frameEnd() {
    State& s = state();
    if (!s.on || !s.inFrame) return;
    s.inFrame = false;
    const Clock::time_point now = Clock::now();

    FrameSample sample;
    sample.intervalMs = s.haveLastFrame ? static_cast<float>(msBetween(s.lastFrameStart, s.frameStart)) : 0.0f;
    sample.cpuMs = static_cast<float>(std::max(0.0, msBetween(s.frameStart, now) - s.frameWaitMs));
    sample.waitMs = static_cast<float>(s.frameWaitMs);
    s.lastFrameStart = s.frameStart;
    if (s.haveLastFrame) {
        s.history[static_cast<size_t>(s.historyNext)] = sample;
        s.historyNext = (s.historyNext + 1) % State::kHistory;
        s.historyCount = std::min(s.historyCount + 1, State::kHistory);
    }
    s.haveLastFrame = true;

    ++s.windowFrames;
    for (int i = 0; i < s.sectionCount; ++i) {
        Section& section = s.sections[i];
        section.windowMs += section.thisFrameMs;
        section.windowMaxMs = std::max(section.windowMaxMs, section.thisFrameMs);
    }
    if (msBetween(s.windowStart, now) >= kWindowSeconds * 1000.0) {
        for (int i = 0; i < s.sectionCount; ++i) {
            Section& section = s.sections[i];
            section.shownSeen = section.windowMs > 0.0;
            section.shownAvgMs = section.windowMs / std::max(1, s.windowFrames);
            section.shownMaxMs = section.windowMaxMs;
            section.windowMs = section.windowMaxMs = 0.0;
        }
        s.windowFrames = 0;
        s.windowStart = now;
        readProcess(now);
    }
}

void gpuFrame(double totalMs, double sceneMs) {
    State& s = state();
    if (!s.on || s.historyCount == 0) return;
    // The queries land a frame or two after their frame: fill the newest one still waiting
    for (int back = 1; back <= std::min(3, s.historyCount); ++back) {
        FrameSample& sample =
            s.history[static_cast<size_t>((s.historyNext - back + State::kHistory) % State::kHistory)];
        if (sample.gpuMs < 0.0f) {
            sample.gpuMs = static_cast<float>(totalMs);
            sample.gpuSceneMs = static_cast<float>(sceneMs);
            return;
        }
    }
}

void setGpuMemorySource(std::function<uint64_t()> source) { gGpuMemory = std::move(source); }

void handleToggleKey() {
    if (awlui::GlobalShortcut(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_P)) {
        setEnabled(!enabled());
    }
}

void renderPanel() {
    State& s = state();
    if (!s.on) return;
    namespace T = awlui::theme;
    using awlui::TextRole;

    // The last 5 s, newest first, and the whole history oldest first for the graph
    std::vector<float>& intervals = gIntervals;
    std::vector<float>& graph = gGraph;
    intervals.clear();
    graph.clear();
    double spanMs = 0.0, cpuSum = 0.0, waitSum = 0.0, gpuSum = 0.0, sceneSum = 0.0;
    int gpuCount = 0, sceneCount = 0;
    const auto sampleAt = [&](int back) -> const FrameSample& {
        return s.history[static_cast<size_t>((s.historyNext - back + State::kHistory) % State::kHistory)];
    };
    for (int back = 1; back <= s.historyCount && spanMs < kStatsMs; ++back) {
        const FrameSample& f = sampleAt(back);
        intervals.push_back(f.intervalMs);
        spanMs += f.intervalMs;
        cpuSum += f.cpuMs;
        waitSum += f.waitMs;
        if (f.gpuMs >= 0.0f) { gpuSum += f.gpuMs; ++gpuCount; }
        if (f.gpuSceneMs >= 0.0f) { sceneSum += f.gpuSceneMs; ++sceneCount; }
    }
    float graphTop = 1.0f;
    for (int back = s.historyCount; back >= 1; --back) {
        graph.push_back(sampleAt(back).intervalMs);
        graphTop = std::max(graphTop, graph.back() * 1.25f);
    }
    const int frames = static_cast<int>(intervals.size());

    const float sc = awlui::Scale();
    bool open = true;
    awlui::ToolWindowSpec spec;
    spec.id = "###awl.frameprofiler";
    spec.title = "Frame profiler";  // a developer tool: English only
    spec.firstSize = ImVec2(380.0f * sc, 600.0f * sc);
    spec.minSize = ImVec2(300.0f * sc, 240.0f * sc);
    spec.placeMin = ImVec2(16.0f * sc, 64.0f * sc);
    spec.placeMax = ImVec2(spec.placeMin.x + spec.firstSize.x, spec.placeMin.y + spec.firstSize.y);
    spec.open = &open;
    const awlui::ToolWindowFrame frame = awlui::BeginToolWindow(spec);
    if (frame.shown) {
        const float left = frame.min.x + 12.0f * sc;
        const float right = frame.max.x - 12.0f * sc;
        const float width = right - left;
        float y = frame.min.y + 8.0f * sc;
        char text[160];

        const auto line = [&](TextRole role, ImVec4 colour, const char* value) {
            awlui::TextAt(ImVec2(left, y), role, value, width, colour);
            y += awlui::LineHeight(role) + 4.0f * sc;
        };
        const auto caption = [&](const char* label) {
            y += 6.0f * sc;
            awlui::MoveTo(ImVec2(left, y));
            awlui::SectionCaption(label, nullptr, T::TextMuted, width);
            y = awlui::Cursor().y + 2.0f * sc;
        };
        // A label at the left and its figure at the right edge
        const auto figure = [&](const char* label, const char* value, ImVec4 colour) {
            awlui::TextAt(ImVec2(left, y), TextRole::Body, label, 0.0f, T::TextSecondary);
            awlui::TextAt(ImVec2(right - awlui::TextWidth(TextRole::Number, value), y + 1.0f * sc), TextRole::Number,
                          value, 0.0f, colour);
            y += awlui::LineHeight(TextRole::Body) + 4.0f * sc;
        };

        line(TextRole::Muted, T::TextMuted, "Ctrl+Shift+P hides it. Frame figures cover the last 5 s.");

        caption("Frames");
        if (frames == 0) {
            line(TextRole::Body, T::TextSecondary, "Waiting for frames: an idle page draws only on input.");
        } else {
            const double avgInterval = spanMs / frames;
            const double avgCpu = cpuSum / frames;
            std::snprintf(text, sizeof(text), "%.1f", frames / (spanMs / 1000.0));
            figure("Frames a second", text, T::TextPrimary);
            std::snprintf(text, sizeof(text), "%.1f / %.1f / %.1f ms", percentile(intervals, 0.5),
                          percentile(intervals, 0.95), percentile(intervals, 1.0));
            figure("Frame time: median / p95 / worst", text, T::TextPrimary);
            std::snprintf(text, sizeof(text), "%.2f ms  %.0f%%", avgCpu,
                          avgInterval > 0.0 ? avgCpu / avgInterval * 100.0 : 0.0);
            figure("CPU work a frame", text, costColour(avgCpu));
            std::snprintf(text, sizeof(text), "%.2f ms", waitSum / frames);
            figure("Waiting for GPU or display", text, T::TextPrimary);
            if (gpuCount > 0) {
                const double avgGpu = gpuSum / gpuCount;
                std::snprintf(text, sizeof(text), "%.2f ms  %.0f%% busy", avgGpu,
                              avgInterval > 0.0 ? avgGpu / avgInterval * 100.0 : 0.0);
                figure("GPU a frame", text, costColour(avgGpu));
                if (sceneCount > 0) {
                    const double scene = sceneSum / sceneCount;
                    std::snprintf(text, sizeof(text), "%.2f / %.2f ms", scene, std::max(0.0, avgGpu - scene));
                    figure("GPU: scene / UI", text, T::TextPrimary);
                }
            } else {
                figure("GPU a frame", "not reported", T::TextMuted);
            }
            y += 4.0f * sc;
            const float graphHeight = 52.0f * sc;
            awlui::Sparkline(ImVec2(left, y), ImVec2(right, y + graphHeight), graph.data(),
                             static_cast<int>(graph.size()), graphTop, T::Info, 1000.0f / 30.0f);
            y += graphHeight + 2.0f * sc;
            line(TextRole::Caption, T::TextMuted, "Frame time, last 20 s; the line, when in range, is 33 ms (30 a second).");
        }

        caption("Process, every 0.5 s");
        if (gProcess.valid) {
            std::snprintf(text, sizeof(text), "%.1f%% of a core  %.2f%% of all", gProcess.corePct, gProcess.totalPct);
            figure("CPU", text, T::TextPrimary);
        }
        std::snprintf(text, sizeof(text), "%.0f MB  %.0f MB private", megabytes(gProcess.workingSet),
                      megabytes(gProcess.privateBytes));
        figure("Memory", text, T::TextPrimary);
        if (gProcess.gpuMemory > 0) {
            std::snprintf(text, sizeof(text), "%.0f MB", megabytes(gProcess.gpuMemory));
            figure("Video memory", text, T::TextPrimary);
        }

        caption("CPU time by section: average / worst, ms");
        // Heaviest first among siblings, children under their parent, so a
        // short panel cuts off only the cheapest rows
        static int order[State::kMaxSections];
        int orderCount = 0;
        const auto addChildren = [&](auto& self, int parent) -> void {
            int children[State::kMaxSections];
            int count = 0;
            for (int i = 0; i < s.sectionCount; ++i) {
                if (s.sections[i].parent == parent && s.sections[i].shownSeen) children[count++] = i;
            }
            std::sort(children, children + count, [&](int a, int b) {
                return s.sections[a].shownAvgMs > s.sections[b].shownAvgMs;
            });
            for (int c = 0; c < count && orderCount < State::kMaxSections; ++c) {
                order[orderCount++] = children[c];
                self(self, children[c]);
            }
        };
        addChildren(addChildren, -1);
        const float rowHeight = awlui::LineHeight(TextRole::Body) + 3.0f * sc;
        for (int o = 0; o < orderCount && y + rowHeight <= frame.max.y; ++o) {
            const Section& section = s.sections[order[o]];
            awlui::TextAt(ImVec2(left + static_cast<float>(section.depth) * 12.0f * sc, y), TextRole::Body,
                          section.name, 0.0f, section.depth == 0 ? T::TextPrimary : T::TextSecondary);
            std::snprintf(text, sizeof(text), "%.2f / %.2f", section.shownAvgMs, section.shownMaxMs);
            awlui::TextAt(ImVec2(right - awlui::TextWidth(TextRole::Number, text), y + 1.0f * sc), TextRole::Number,
                          text, 0.0f, costColour(section.shownAvgMs));
            y += rowHeight;
        }
    }
    awlui::EndToolWindow();
    if (!open) setEnabled(false);
}

void renderFloorReadout(float worldX, float worldY) {
    ImGui::SetNextWindowPos(ImVec2(10, 30), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.7f);
    if (ImGui::Begin("##FloorCoords", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove)) {
        ImGui::Text("Floor X: %.2f", worldX);
        ImGui::Text("Floor Y: %.2f", worldY);
    }
    ImGui::End();
}

}  // namespace perf
