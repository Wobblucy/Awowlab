#pragma once

// Where the app goes when a replay closes. Kept apart from Application so the
// rules can be tested without a window.
namespace awow {

enum class ReplaySource {
    LocalLog,
    // Any WarcraftLogs report, including a fight opened from the cache list
    WarcraftLogs,
};

// Why the replay's render loop ended
enum class ReplayExit {
    Closed,           // window closed, or a file arrived from another instance
    ReturnHome,       // File > Return to Home
    ChangeEncounter,  // File > Change Encounter
    Refresh,          // F5
};

enum class ReplayNext {
    Leave,              // back to the landing page loop
    EncounterSelector,  // local log: pick another encounter
    RescanThenSelect,   // local log: read what was appended, then pick
    FightSelector,      // WarcraftLogs: pick another fight from the same report
};

constexpr ReplayNext nextAfterReplay(ReplaySource source, ReplayExit exit) {
    switch (exit) {
        case ReplayExit::Closed:
        case ReplayExit::ReturnHome:
            return ReplayNext::Leave;
        case ReplayExit::ChangeEncounter:
            return source == ReplaySource::WarcraftLogs ? ReplayNext::FightSelector
                                                        : ReplayNext::EncounterSelector;
        case ReplayExit::Refresh:
            // A report has no file that grows, so F5 just reopens its fight list
            return source == ReplaySource::WarcraftLogs ? ReplayNext::FightSelector
                                                        : ReplayNext::RescanThenSelect;
    }
    return ReplayNext::Leave;
}

}  // namespace awow
