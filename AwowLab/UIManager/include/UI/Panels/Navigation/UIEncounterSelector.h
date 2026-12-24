#pragma once
#include "UI/LandingPage/PullList.h"
#include <cstdint>
#include <string>
#include <vector>

struct EncounterSegment;

// Picking a pull from a combat log, drawn as the home page's rows
class UIEncounterSelector {
public:
    UIEncounterSelector() = default;

    // The log's pulls as its scan found them; `logPath` names it, and the
    // fight index supplies what it knows of each pull's group
    void setEncounters(const std::vector<EncounterSegment>& encounters, const std::string& logPath = {});

    // Draws the screen; returns true once a pull was chosen
    bool render();

    // The chosen pull, as an index into the encounters given
    size_t getSelectedEncounterIndex() const { return selectedIndex_; }

    bool isRefreshRequested() const { return refreshRequested_; }
    void clearRefreshRequest() { refreshRequested_ = false; }
    bool isReturnToHomeRequested() const { return returnToHomeRequested_; }

    // Kept for callers; the rows say what the scan found
    void setFileInfo(size_t totalLines, size_t parsedBytes, size_t totalBytes);

private:
    std::vector<EncounterSegment> encounters_;
    std::string logName_;
    PullList list_;
    size_t selectedIndex_ = 0;
    bool encounterSelected_ = false;
    bool refreshRequested_ = false;
    bool returnToHomeRequested_ = false;
};
