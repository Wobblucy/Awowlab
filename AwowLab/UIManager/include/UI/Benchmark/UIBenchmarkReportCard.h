#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <imgui.h>

#include "Core/Benchmark/BenchmarkComparison.h"
#include "Core/Benchmark/BenchmarkSession.h"
#include "Core/Benchmark/MentorProfile.h"

// Report card comparing the user's pull with a reference log.
//
// Reads a finished BenchmarkResult and draws it. The analysis lives in
// Core/Benchmark; this panel only words and lays it out.
//
// Findings are phrased as differences, not mistakes. The log cannot see group
// composition, assignments, or who a mechanic targeted, so "3.2s later than
// the reference" is stated but "too slow" is not.

class SpellIconLoader;

namespace benchmark_ui {

// What the user asked to do next.
enum class ReportAction : uint8_t {
    None = 0,
    OpenReplay,       // Open the replay with both actors overlaid
    JumpToTime,       // Scrub the replay to a specific finding
    ReviewClasses,    // Blocked on unconfirmed spells; go and rule on them
    ChangeMentor,     // Pick a different reference
    RebuildMentor,    // Re-cut the reference from its own log under new rulings
    ShowLivePull,     // Watching live: show the pull at getRequestedLivePull()
    Dismiss,
};

struct ReportContext {
    const benchmark::BenchmarkResult* result = nullptr;
    // BenchmarkSession::resultGeneration() of `result`
    uint64_t generation = 0;
    const benchmark::MentorProfile* userProfile = nullptr;
    const benchmark::MentorProfile* mentorProfile = nullptr;

    // Display names, resolved by the caller so this panel needs no database.
    // Pointers rather than copies because the context is rebuilt every frame;
    // the session that owns the maps outlives the card.
    const std::unordered_map<uint32_t, std::string>* spellNames = nullptr;
    const std::unordered_map<uint32_t, std::string>* npcNames = nullptr;

    std::string userName;
    std::string mentorName;
    std::string encounterName;

    SpellIconLoader* iconLoader = nullptr;

    // Set when the rulings have changed since these profiles were built.
    // Re-running the comparison is not enough, because which spells count as
    // burst (or count at all) is decided during extraction, so the card shows
    // a notice instead.
    bool profilesStale = false;

    // Live mode only: what the watcher is doing right now. Re-reading a raid
    // pull takes seconds, so the card shows this instead of looking frozen.
    // Empty outside live mode.
    std::string liveStatus;
    // Live mode: every pull of the watch, and the one the card shows
    const std::vector<benchmark::BenchmarkSession::LivePull>* livePulls = nullptr;
    int shownLivePull = -1;
    // A pull is being read right now
    bool liveReading = false;

    // False when the reference predates origin tracking, or came from a flow
    // that never had a path to record. The rebuild offer is hidden in that
    // case rather than shown and then failing.
    bool canRebuild = false;
};

class UIBenchmarkReportCard {
public:
    UIBenchmarkReportCard();
    ~UIBenchmarkReportCard();

    // Draws the card. Returns what the user asked for, if anything.
    ReportAction render(const ReportContext& context);

    bool isVisible() const { return visible_; }
    void setVisible(bool visible);
    void toggleVisible() { setVisible(!visible_); }

    // Time the user clicked through to, valid when render() returned
    // JumpToTime.
    int32_t getRequestedTimeMs() const { return requestedTimeMs_; }
    // The live pull to show, valid when render() returned ShowLivePull
    int getRequestedLivePull() const { return requestedLivePull_; }

private:
    // The verdict line, then both pulls and their difference as one table
    void renderVerdict(const ReportContext& context, float left, float right);
    void renderVersus(const ReportContext& context, float left, float right);
    // Every condition a comparison needs, the one that failed marked, and
    // its fix
    void renderBlocked(const ReportContext& context, ReportAction& action, float left, float right);
    // The engine's findings, largest first, grouped by weight; each leads to
    // the tab that explains it
    void renderFindingLedger(const ReportContext& context, float width);
    // Sends the user to where a finding is explained
    void openFinding(const benchmark::Finding& finding);
    // A finding as one sentence: what differed and by how much
    std::string describeFinding(const ReportContext& context, const benchmark::Finding& finding) const;

    // The tabs (ReportCardTabs.cpp), drawn from a model built once per
    // comparison: did the cooldowns go out on time, which spells and targets
    // lost damage, and when the gap grew
    struct CardModel;
    void buildModel(const ReportContext& context);
    void renderCooldowns(const ReportContext& context, float width);
    void renderDamage(const ReportContext& context, float width);
    void renderOverTime(const ReportContext& context, float width);

    // Both paths through the pull, optionally re-expressed relative to the
    // boss so two pulls fought in different corners still line up.
    void renderMovementSection(const ReportContext& context);

    std::string spellName(const ReportContext& context, uint32_t spellId) const;
    std::string npcName(const ReportContext& context, uint32_t npcId) const;

    bool visible_ = false;
    bool justOpened_ = false;
    ImVec4 userColour_ = ImVec4(1, 1, 1, 1);   // the user's series, their class colour
    int activeTab_ = 0;
    int32_t requestedTimeMs_ = -1;
    int requestedLivePull_ = -1;

    // The strip under the bar while watching live: one mark per pull
    void renderLiveStrip(const ReportContext& context, float left, float right, float top, float height,
                         float margin, ReportAction& action);

    // Icon mappings are requested once per open; the set of ids the card can
    // show does not change while it is open.
    bool iconsPreloaded_ = false;

    // Set by a section that has no way to return an action of its own, and
    // consumed by render() at the end of the frame.
    ReportAction pendingAction_ = ReportAction::None;

    std::unique_ptr<CardModel> model_;
    // The finding the keys act on; the window open and under the keys on
    // Cooldowns; the damage row marked by a finding (section, row); the time
    // the hairline is held at on Over time. -1 for none.
    int findingCursor_ = -1;
    int openWindow_ = -1;
    int windowCursor_ = -1;
    std::pair<int, int> damageCursor_{-1, -1};
    int32_t pinnedMs_ = -1;
    // Set when a finding opened another tab, so Esc goes back to it
    bool cameFromFinding_ = false;

    // Set by a right-click on a buff row, applied after the frame closes -
    // rewriting the classification mid-draw would invalidate the very list
    // being iterated.
    uint32_t pendingBlacklist_ = 0;

    // Absolute coordinates or offsets from the boss. Relative is the default
    // because two pulls of the same fight rarely happen in the same spot.
    bool movementRelative_ = true;

    // Movement playback runs on its own clock rather than the replay's, so it
    // can go faster (20x) than the replay allows.
    bool moviePlaying_ = false;
    float movieSpeed_ = 4.0f;
    double movieTimeMs_ = 0.0;
    int movieTrailIndex_ = 2;   // Into kTrailOptions
};

} // namespace benchmark_ui
